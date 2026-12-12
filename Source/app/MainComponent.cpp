#include "app/MainComponent.h"
#include "ui/DeskEvents.h"
#include <juce_opengl/juce_opengl.h>
#include "ui/RoutingPanel.h"
#include "ui/Panels.h"
#include "ui/UpdatePanel.h"
#include "app/Session.h"
#include "app/AppSettings.h"
#include "ui/Theme.h"
#include "ui/OpenMixLookAndFeel.h"
#include "ui/SettingsPanel.h"
#include "ui/TrayIcon.h"
#include "ui/HotkeysPanel.h"
#include "ui/SoundboardBrowser.h"
#include "engine/AppCapture.h"
#include <cstring>
#include <thread>

// For restartApp; declared here to keep <windows.h> out of this file (as Main.cpp does).
extern "C" __declspec (dllimport) unsigned long __stdcall GetCurrentProcessId();

// Windows 11 window corners (DWM): rounded normally, square while maximised.
#pragma comment (lib, "dwmapi.lib")
extern "C" __declspec (dllimport) long __stdcall DwmSetWindowAttribute (void* hwnd, unsigned long attribute, const void* value, unsigned long size);

static void setRoundCorners (juce::Component& window, bool round)
{
    if (auto* peer = window.getPeer())
    {
        const int preference = round ? 2 : 1;   // DWMWCP_ROUND : DWMWCP_DONOTROUND
        DwmSetWindowAttribute (peer->getNativeHandle(), 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &preference, sizeof (preference));
    }
}

// Console gaps.
static int stripGap()   { return 6; }
static int sectionGap() { return 16; }   // space between inputs and the master section
static int consolePad() { return 16; }

//==============================================================================
// ConsoleContent

ConsoleContent::ConsoleContent (MixerEngine& e) : soundboard (e), engine (e)
{
    // The soundboard lives in the main window's sidebar (MainComponent adds it there).

    for (int s = 0; s < kNumStrips; ++s)
    {
        strips[(size_t) s] = std::make_unique<StripView> (engine, s);
        strips[(size_t) s]->onLayoutChanged = [this] { relayout(); };
        addChildComponent (*strips[(size_t) s]);
    }

    for (int b = 0; b < kNumBuses; ++b)
    {
        buses[(size_t) b] = std::make_unique<BusView> (engine, b);
        buses[(size_t) b]->onLayoutChanged = [this] { relayout(); };
        addChildComponent (*buses[(size_t) b]);
    }

    addStripButton.setButtonText ("+ Strip");
    addBusButton.setButtonText ("+ Bus");
    addStripButton.setTitle ("Add input strip");
    addStripButton.setTooltip ("Add an input strip (up to " + juce::String (kNumUserStrips) + ").");
    addStripButton.onClick = [this]
    {
        if (engine.addStrip() >= 0)
        {
            relayout();
            Session::save (engine);
        }
    };
    makeClickable (addStripButton);
    addChildComponent (addStripButton);

    addBusButton.setTitle ("Add bus");
    addBusButton.setTooltip ("Add an output bus: A for hardware outputs, B for virtual ones.");
    addBusButton.onClick = [this] { showAddBusMenu(); };
    makeClickable (addBusButton);
    addChildComponent (addBusButton);

    relayout();
}

void ConsoleContent::showAddBusMenu()
{
    // Pick the group first (Hardware = A slots, Virtual = B slots), then a name;
    // the bus takes the next free slot in that group.
    juce::PopupMenu menu;
    menu.addItem ("Hardware bus (A)...", engine.findNextFreeSlotInGroup (false) >= 0, false,
                  [this] { askBusName (false); });
    menu.addItem ("Virtual bus (B)...", engine.findNextFreeSlotInGroup (true) >= 0, false,
                  [this] { askBusName (true); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (addBusButton));
}

void ConsoleContent::askBusName (bool virtualGroup)
{
    const int slot = engine.findNextFreeSlotInGroup (virtualGroup);
    if (slot < 0)
        return;

    const auto groupName = virtualGroup ? juce::String ("virtual (B)") : juce::String ("hardware (A)");
    const auto slotName = virtualGroup && ! omx::isVirtualBusSlot (slot) ? engine.borrowedBusName (slot)
                                                                         : juce::String (kBusNames[slot]);
    auto* w = new juce::AlertWindow ("Add a " + groupName + " bus",
                                     "It takes the next free slot in the " + groupName + " group ("
                                     + slotName + "). Give it a custom name, or leave "
                                     "it empty for the default name.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", "", "Bus name (optional)");
    w->addButton ("Add bus", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<ConsoleContent> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, slot, virtualGroup] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        safe->engine.addBus (slot, virtualGroup);
        const auto name = w->getTextEditorContents ("name").trim();
        if (name.isNotEmpty())
            safe->engine.setBusName (slot, name);   // empty = default A1..A4 / B1..B4 (B5.. when borrowed)
        safe->relayout();
        Session::save (safe->engine);
    }), true);
}

void ConsoleContent::relayout()
{
    for (int s = 0; s < kNumStrips; ++s)
    {
        const bool on = engine.getStrip (s).active.load();
        // Spill: only the strips of one fader group are on the desk.
        strips[(size_t) s]->setVisible (on && (spillGroup == 0 || engine.getStrip (s).linkGroup.load() == spillGroup));
        if (on)
            strips[(size_t) s]->refreshFromStrip();   // send keys follow the active buses
    }

    for (int b = 0; b < kNumBuses; ++b)
    {
        buses[(size_t) b]->setVisible (engine.getBus (b).active.load());
        buses[(size_t) b]->refreshFromBus();
        buses[(size_t) b]->repaint();
    }

    soundboard.refresh();   // its send keys follow the active buses
    addStripButton.setVisible (engine.getNumActiveUserStrips() < kNumUserStrips);
    addBusButton.setVisible (engine.getNumActiveBuses() < kNumBuses);

    if (onSizeChanged)
        onSizeChanged();
    {
        // Columns that moved (a drag, fold, spill, a strip added or removed) slide to their place.
        const juce::ScopedValueSetter<bool> slide (animateLayout, isShowing());
        resized();
    }
    repaint();
}

void ConsoleContent::place (juce::Component& c, juce::Rectangle<int> b)
{
    auto& animator = juce::Desktop::getInstance().getAnimator();
    if (c.getProperties()["dragging"])
    {
        // Being dragged: it follows the mouse sideways; only its size and height come from the layout.
        c.setBounds (c.getX(), b.getY(), b.getWidth(), b.getHeight());
        return;
    }
    if (animateLayout && ! c.getBounds().isEmpty() && c.getBounds() != b)
    {
        if (animator.getComponentDestination (&c) != b)
            animator.animateComponent (&c, b, 1.0f, 170, false, 1.0, 0.2);
        return;
    }
    if (animator.isAnimating (&c))
        animator.cancelAnimation (&c, false);
    c.setBounds (b);
}

int ConsoleContent::requiredBayTop() const
{
    int need = 240;
    for (int s = 0; s < kNumStrips; ++s)
        if (engine.getStrip (s).active.load())
            need = juce::jmax (need, strips[(size_t) s]->requiredBayTop());
    for (int b = 0; b < kNumBuses; ++b)
        if (engine.getBus (b).active.load())
            need = juce::jmax (need, buses[(size_t) b]->requiredBayTop());
    return need;
}

int ConsoleContent::minimumHeight() const
{
    const int minBay = 184;
    return 26 + requiredBayTop() + minBay + consolePad();
}

int ConsoleContent::minimumWidth() const
{
    const bool hasVirtualStrip = engine.getStrip (kVirtualCableStrip).active.load();
    const int nUser = engine.getNumActiveUserStrips();
    const int ns = juce::jmax (1, nUser + (hasVirtualStrip ? 1 : 0));
    const int inputGroupGap = (hasVirtualStrip && nUser > 0) ? groupGap() : 0;
    const int foldedW = StripView::foldedWidth (engine);
    int foldedSaving = 0;   // folded strips may differ from minWidth, wide ones are wider
    for (int s = 0; s < kNumStrips; ++s)
        if (engine.getStrip (s).active.load())
            foldedSaving += StripView::minWidth() - strips[(size_t) s]->columnWidth (StripView::minWidth(), foldedW);
    const int nb = juce::jmax (1, engine.getNumActiveBuses());
    int nA = 0, nB = 0;
    for (int b = 0; b < kNumBuses; ++b)
        if (engine.getBus (b).active.load())
            (engine.isVirtualBus (b) ? nB : nA)++;
    const int gap = (nA > 0 && nB > 0) ? groupGap() : 0;
    const int desk = ns * StripView::minWidth() - foldedSaving + (ns - 1) * stripGap() + inputGroupGap
                   + sectionGap()
                   + juce::jmax (nb * (BusView::isFolded() ? BusView::foldedWidth (engine) : BusView::minWidth()) + (nb - 1) * stripGap() + gap, 150);
    return consolePad() * 2 + desk;
}

void ConsoleContent::paint (juce::Graphics& g)
{
    const auto clearOf = [] (juce::Rectangle<int> legend, const juce::Component& button)
    {
        return button.isVisible() && button.getX() < legend.getRight() ? legend.withRight (button.getX() - 4) : legend;
    };
    if (! virtualStripLegend.isEmpty())
        Theme::drawLegend (g, virtualStripLegend.getWidth() < 100 ? "Cable" : "Virtual Cable", clearOf (virtualStripLegend, addStripButton));
    if (! inputsLegend.isEmpty())
    {
        const int labelsRight = addStripButton.getX() - 4;
        if (labelsRight - inputsLegend.getX() > 40)
            Theme::drawLegend (g, spillGroup > 0 ? "Group " + juce::String (spillGroup) + " only" : juce::String ("Inputs"),
                               inputsLegend.withRight (labelsRight));
    }
    if (! hardwareLegend.isEmpty())
        Theme::drawLegend (g, "Hardware", clearOf (hardwareLegend, addBusButton));
    if (! virtualLegend.isEmpty())
        Theme::drawLegend (g, "Virtual", clearOf (virtualLegend, addBusButton));

    // Divider between the pinned virtual-cable strip and the regular input strips.
    if (inputGroupDividerX > 0)
    {
        g.setColour (Theme::p().line);
        g.fillRect (inputGroupDividerX, groupDividerTop, 1, groupDividerBottom - groupDividerTop);
    }

    // Divider between the input channels and the master section, as on a desk.
    g.setColour (Theme::p().line);
    g.fillRect (dividerX, groupDividerTop, 1, deskBottom - groupDividerTop);

    // Divider between the Hardware and Virtual bus groups.
    if (groupDividerX > 0)
    {
        g.setColour (Theme::p().line);
        g.fillRect (groupDividerX, groupDividerTop, 1, groupDividerBottom - groupDividerTop);
    }
}

void ConsoleContent::resized()
{
    auto r = getLocalBounds().reduced (consolePad(), 0).withTrimmedBottom (consolePad());

    const bool hasVirtualStrip = strips[(size_t) kVirtualCableStrip]->isVisible();
    // Folded and narrow strips have a fixed width; normal ones share the space with the buses,
    // wide ones take 1.5 shares (counted in half shares).
    const int foldedW = StripView::foldedWidth (engine);
    int nUser = 0, fixedW = 0, flexHalves = 0;
    for (int s = 0; s < kNumStrips; ++s)
        if (auto& v = *strips[(size_t) s]; v.isVisible())
        {
            nUser += s < kNumUserStrips ? 1 : 0;
            if (v.isFolded() || v.isHidden (StripView::WidthNarrow))
                fixedW += v.columnWidth (0, foldedW);
            else
                flexHalves += v.isHidden (StripView::WidthWide) ? 3 : 2;
        }
    const int nVisible = nUser + (hasVirtualStrip ? 1 : 0);
    const int inputGroupGap = (hasVirtualStrip && nUser > 0) ? groupGap() : 0;
    const int nb = juce::jmax (1, engine.getNumActiveBuses());
    constexpr int soundW = 0;   // the soundboard is in the sidebar, outside the desk

    // Narrow console columns: strips and buses share the width within their (narrow) limits;
    // past those limits the desk is centred.
    // The bus groups get a gap + divider between them when both have active buses.
    int nA = 0, nB = 0;
    for (int b = 0; b < kNumBuses; ++b)
        if (engine.getBus (b).active.load())
            (engine.isVirtualBus (b) ? nB : nA)++;
    const int busGroupGap = (nA > 0 && nB > 0) ? groupGap() : 0;

    const int avail = r.getWidth() - sectionGap() - soundW - (juce::jmax (1, nVisible) - 1) * stripGap() - inputGroupGap
                    - (nb - 1) * stripGap() - busGroupGap - fixedW;
    const int unit = avail * 2 / (flexHalves + 2 * nb);
    const int stripW = juce::jlimit (StripView::minWidth(), StripView::maxWidth(), unit);
    const auto widthOf = [&] (int s) { return strips[(size_t) s]->columnWidth (stripW, foldedW); };
    int flexW = 0;
    for (int s = 0; s < kNumStrips; ++s)
        if (auto& v = *strips[(size_t) s]; v.isVisible() && ! v.isFolded() && ! v.isHidden (StripView::WidthNarrow))
            flexW += widthOf (s);
    const int busW = BusView::isFolded() ? BusView::foldedWidth (engine)
                                         : juce::jlimit (BusView::minWidth(), BusView::maxWidth(), (avail - flexW) / nb);

    const int virtualStripW = hasVirtualStrip ? widthOf (kVirtualCableStrip) : 0;
    int userStripsW = 0;
    for (int s = 0; s < kNumUserStrips; ++s)
        if (strips[(size_t) s]->isVisible())
            userStripsW += widthOf (s) + (userStripsW > 0 ? stripGap() : 0);
    const int inputsW = virtualStripW + inputGroupGap + userStripsW;
    const int outputsW = juce::jmax (nb * busW + (nb - 1) * stripGap() + busGroupGap, 150);
    const int deskW = inputsW + sectionGap() + soundW + outputsW;
    deskBottom = r.getBottom();
    r = r.withSizeKeepingCentre (juce::jmin (r.getWidth(), deskW), r.getHeight());

    // Section legends, with the add buttons at their right end. The pinned virtual-cable
    // strip sits on the far left with its own legend; Inputs + "+ Strip" sit to its right.
    auto legends = r.removeFromTop (26);
    auto allInputsLegend = legends.removeFromLeft (inputsW);
    virtualStripLegend = hasVirtualStrip ? allInputsLegend.removeFromLeft (virtualStripW) : juce::Rectangle<int>();
    if (inputGroupGap > 0)
        allInputsLegend.removeFromLeft (inputGroupGap);
    inputsLegend = nUser > 0 ? allInputsLegend : juce::Rectangle<int>();
    legends.removeFromLeft (sectionGap());
    outputsLegend = legends;
    const int aW = nA > 0 ? nA * busW + (nA - 1) * stripGap() : 0;
    const int bW = nB > 0 ? nB * busW + (nB - 1) * stripGap() : 0;
    hardwareLegend = nA > 0 ? outputsLegend.withWidth (aW) : juce::Rectangle<int>();
    virtualLegend = nB > 0 ? outputsLegend.withTrimmedLeft (aW + busGroupGap).withWidth (bW) : juce::Rectangle<int>();

    // The add buttons shrink to "+" where a full one would cover the legend (a folded desk).
    const auto stripBtnArea = ! inputsLegend.isEmpty() ? inputsLegend : virtualStripLegend;
    const bool smallStrip = stripBtnArea.getWidth() < 72 + 70;
    const int stripBtnW = smallStrip ? 24 : 72;
    addStripButton.setButtonText (smallStrip ? "+" : "+ Strip");
    addStripButton.setBounds (stripBtnArea.withTrimmedLeft (juce::jmax (0, stripBtnArea.getWidth() - stripBtnW))
                                          .withSizeKeepingCentre (juce::jmin (stripBtnW, stripBtnArea.getWidth()), 22));
    const auto lastBusLegend = nB > 0 ? virtualLegend : hardwareLegend;
    const bool smallBus = outputsLegend.getRight() - lastBusLegend.getX() < 64 + 70;
    const int busBtnW = smallBus ? 24 : 64;
    addBusButton.setButtonText (smallBus ? "+" : "+ Bus");
    addBusButton.setBounds (outputsLegend.withTrimmedLeft (outputsLegend.getWidth() - busBtnW).withSizeKeepingCentre (busBtnW, 22));
    groupDividerTop = legends.getBottom();

    // Pinned temporary virtual-cable strip on the far left, separated from regular inputs.
    inputGroupDividerX = 0;
    if (hasVirtualStrip)
    {
        auto* vs = strips[(size_t) kVirtualCableStrip].get();
        place (*vs, r.removeFromLeft (virtualStripW));
        r.removeFromLeft (stripGap());
        if (inputGroupGap > 0)
        {
            inputGroupDividerX = r.getX() + (inputGroupGap - stripGap()) / 2;
            r.removeFromLeft (inputGroupGap);
        }
    }

    for (int s : engine.stripOrder)
    {
        if (! strips[(size_t) s]->isVisible())
            continue;
        place (*strips[(size_t) s], r.removeFromLeft (widthOf (s)));
        r.removeFromLeft (stripGap());
    }

    r.removeFromLeft (sectionGap() - stripGap());
    dividerX = r.getX() - sectionGap() / 2;
    groupDividerBottom = deskBottom;

    // Buses in display order, with the group gap + divider between the A and B groups.
    groupDividerX = 0;
    int placed = 0;
    for (int b : engine.getBusDisplayOrder())
    {
        if (! buses[(size_t) b]->isVisible())
            continue;
        if (engine.isVirtualBus (b) && placed == nA && busGroupGap > 0)
        {
            groupDividerX = r.getX() + busGroupGap / 2;
            r.removeFromLeft (busGroupGap);
        }
        place (*buses[(size_t) b], r.removeFromLeft (busW));
        r.removeFromLeft (stripGap());
        ++placed;
    }
}

//==============================================================================
// StatusDisplay

    namespace
{
    int textWidthPx (const juce::Font& f, const juce::String& s)
    {
        return (int) std::ceil (juce::GlyphArrangement::getStringWidth (f, s)) + 3;
    }

    juce::String compactDriverName (const juce::String& rawType)
    {
        if (rawType.containsIgnoreCase ("ASIO"))
            return "ASIO";
        if (rawType.containsIgnoreCase ("Exclusive"))
            return "WASAPI EXCL";
        if (rawType.containsIgnoreCase ("Low Latency"))
            return "WASAPI LL";
        if (rawType.containsIgnoreCase ("Windows Audio") || rawType.containsIgnoreCase ("WASAPI"))
            return "WASAPI";
        if (rawType.containsIgnoreCase ("DirectSound"))
            return "DSOUND";
        return rawType.toUpperCase();
    }

    juce::String shortDriverButtonLabel (const juce::String& rawType)
    {
        if (rawType.containsIgnoreCase ("ASIO"))
            return "ASIO";
        if (rawType.containsIgnoreCase ("Exclusive"))
            return "WASAPI Excl";
        if (rawType.containsIgnoreCase ("Low Latency"))
            return "WASAPI Low-Lat";
        if (rawType.containsIgnoreCase ("Windows Audio") || rawType.containsIgnoreCase ("WASAPI"))
            return "WASAPI Shared";
        if (rawType.containsIgnoreCase ("DirectSound"))
            return "DirectSound";
        return rawType;
    }

    juce::String driverButtonTooltip (const juce::String& rawType)
    {
        if (rawType.containsIgnoreCase ("ASIO"))
            return "Native ASIO (~1-3 ms): lowest hardware latency when your audio interface provides an ASIO driver.";
        if (rawType.containsIgnoreCase ("Exclusive"))
            return "WASAPI Exclusive (~1.3-4 ms, like VoiceMeeter WDM/KS): direct hardware buffer, takes exclusive control of the output device.";
        if (rawType.containsIgnoreCase ("Low Latency"))
            return "WASAPI Low Latency (~2.7-5 ms via IAudioClient3): sub-10 ms shared mode while letting other apps use the same output.";
        if (rawType.containsIgnoreCase ("Windows Audio") || rawType.containsIgnoreCase ("WASAPI"))
            return "Standard Windows Audio shared mode (~10 ms floor enforced by Windows audio engine).";
        if (rawType.containsIgnoreCase ("DirectSound"))
            return "Legacy DirectSound (~30-60 ms): compatibility fallback only.";
        return rawType;
    }
}

StatusDisplay::StatusDisplay() : juce::Button ({})
{
    makeClickable (*this);
    setWantsKeyboardFocus (true);
    setTooltip ("Audio settings: driver (ASIO or Windows Audio), output device, channels, sample rate and buffer size.");
}

void StatusDisplay::setAudioState (const State& s)
{
    if (audio.active == s.active
        && audio.driverBadge == s.driverBadge
        && audio.deviceName == s.deviceName
        && audio.rateAndBuf == s.rateAndBuf
        && audio.latency == s.latency
        && audio.dropouts == s.dropouts)
        return;

    audio = s;
    repaint();
}

int StatusDisplay::idealWidth (int maxWidth) const
{
    const auto badgeFont = Theme::ui (10.0f, true).withExtraKerningFactor (0.04f);
    const auto nameFont  = Theme::ui (11.5f, true);
    const auto monoFont  = Theme::mono (11.0f);

    if (! audio.active)
    {
        const auto label = juce::String::fromUTF8 ("No audio device \xc2\xb7 Setup");
        const int w = 42 + textWidthPx (nameFont, label);
        return juce::jmin (maxWidth, juce::jmax (170, w));
    }

    int w = 22;   // outer horizontal padding + slack
    if (audio.driverBadge.isNotEmpty())
        w += textWidthPx (badgeFont, audio.driverBadge) + 14 + 8;

    const int devW = juce::jmin (340, textWidthPx (nameFont, audio.deviceName) + 6);
    w += devW;

    if (audio.rateAndBuf.isNotEmpty())
        w += 18 + textWidthPx (monoFont, audio.rateAndBuf);
    if (audio.latency.isNotEmpty())
        w += 18 + textWidthPx (monoFont, audio.latency);
    if (audio.dropouts > 0)
    {
        const juce::String dropTxt = juce::String (audio.dropouts) + (audio.dropouts == 1 ? " xrun" : " xruns");
        w += 14 + textWidthPx (monoFont, dropTxt) + 12;
    }

    return juce::jlimit (170, juce::jmax (170, maxWidth), w);
}

void StatusDisplay::paintButton (juce::Graphics& g, bool highlighted, bool down)
{
    const auto& t = Theme::p();
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    const float radius = 5.0f;

    auto fill = down ? t.selBg.darker (0.08f)
              : highlighted ? (t.dark ? t.raised : t.selBg.darker (0.04f))
                            : t.selBg;
    g.setColour (fill);
    g.fillRoundedRectangle (bounds, radius);

    const auto edge = ! audio.active ? t.meterMid.withAlpha (0.65f)
                                     : t.line.interpolatedWith (t.controlEdge, highlighted ? 0.78f : 0.35f);
    g.setColour (edge);
    g.drawRoundedRectangle (bounds, radius, 1.0f);

    if (hasKeyboardFocus (false))
        Theme::drawFocusRing (g, bounds, radius);

    auto area = getLocalBounds().reduced (10, 0);
    const auto badgeFont = Theme::ui (10.0f, true).withExtraKerningFactor (0.04f);
    const auto nameFont  = Theme::ui (11.5f, true);
    const auto monoFont  = Theme::mono (11.0f);

    if (! audio.active)
    {
        const auto label = juce::String::fromUTF8 ("No audio device \xc2\xb7 Setup");
        const int naturalW = textWidthPx (nameFont, label);
        g.setColour (t.meterMid);
        g.fillEllipse (area.removeFromLeft (9).withSizeKeepingCentre (6, 6).toFloat());
        area.removeFromLeft (7);
        g.setFont (nameFont);
        g.setColour (t.text);
        g.drawText (label, area, juce::Justification::centredLeft, area.getWidth() < naturalW);
        return;
    }

    // Left driver badge ("ASIO", "WASAPI")
    if (audio.driverBadge.isNotEmpty() && area.getWidth() > 120)
    {
        const int bw = textWidthPx (badgeFont, audio.driverBadge) + 12;
        auto badge = area.removeFromLeft (bw).withSizeKeepingCentre (bw, 17).toFloat();
        g.setColour (t.dark ? t.raised.withAlpha (0.95f) : t.panel);
        g.fillRoundedRectangle (badge, 3.5f);
        g.setColour (t.textDim);
        g.setFont (badgeFont);
        g.drawText (audio.driverBadge, badge, juce::Justification::centred, false);
        area.removeFromLeft (8);
    }

    auto drawRightSep = [&]
    {
        area.removeFromRight (8);
        g.setColour (t.line);
        g.fillRect (area.getRight(), area.getCentreY() - 6, 1, 12);
        area.removeFromRight (8);
    };

    // Rightmost: dropout badge (shown only when > 0 so clean sessions stay uncluttered)
    if (audio.dropouts > 0 && area.getWidth() > 130)
    {
        const juce::String dropTxt = juce::String (audio.dropouts) + (audio.dropouts == 1 ? " xrun" : " xruns");
        const int dw = textWidthPx (monoFont, dropTxt) + 12;
        auto pill = area.removeFromRight (dw).withSizeKeepingCentre (dw, 18).toFloat();
        g.setColour (t.mute.withAlpha (0.18f));
        g.fillRoundedRectangle (pill, 3.5f);
        g.setColour (t.dark ? juce::Colour (0xffff8589) : t.mute);
        g.setFont (monoFont);
        g.drawText (dropTxt, pill, juce::Justification::centred, false);
        area.removeFromRight (8);
    }

    // Latency
    if (audio.latency.isNotEmpty() && area.getWidth() > 120)
    {
        const int lw = textWidthPx (monoFont, audio.latency);
        g.setFont (monoFont);
        g.setColour (t.textDim);
        g.drawText (audio.latency, area.removeFromRight (lw), juce::Justification::centredRight, false);
        drawRightSep();
    }

    // Sample rate & buffer
    if (audio.rateAndBuf.isNotEmpty() && area.getWidth() > 140)
    {
        const int rw = textWidthPx (monoFont, audio.rateAndBuf);
        g.setFont (monoFont);
        g.setColour (t.textDim);
        g.drawText (audio.rateAndBuf, area.removeFromRight (rw), juce::Justification::centredRight, false);
        drawRightSep();
    }

    // Device name gets remaining space and truncates cleanly only if needed
    const int naturalDevW = textWidthPx (nameFont, audio.deviceName);
    g.setFont (nameFont);
    g.setColour (t.text);
    g.drawText (audio.deviceName, area, juce::Justification::centredLeft, area.getWidth() < naturalDevW);
}

//==============================================================================
// StatusBar

void StatusBar::setTelemetry (const Telemetry& next)
{
    if (telemetry.live == next.live
        && telemetry.locked == next.locked
        && telemetry.cpuPercent == next.cpuPercent
        && telemetry.recBadge == next.recBadge
        && telemetry.scanBadge == next.scanBadge
        && telemetry.deviceBadge == next.deviceBadge
        && telemetry.noteText == next.noteText)
        return;

    telemetry = next;
    repaint();
}

void StatusBar::setServices (std::vector<Service> s)
{
    const bool same = s.size() == services.size()
        && std::equal (s.begin(), s.end(), services.begin(), [] (const Service& a, const Service& b)
                       { return a.id == b.id && a.label == b.label && a.detail == b.detail && a.state == b.state; });
    if (same)
        return;
    services = std::move (s);
    setTitle ("Status bar");
    repaint();
}

void StatusBar::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto barBg = t.dark ? juce::Colour (0xff1e1e23) : t.panel.darker (0.03f);
    g.setColour (barBg);
    g.fillRect (getLocalBounds());
    g.setColour (t.line);
    g.fillRect (getLocalBounds().withHeight (1));

    constexpr int pillH = 26;
    constexpr float pillR = 5.0f;
    auto area = getLocalBounds().reduced (consolePad(), 0).withTrimmedRight (reservedRight);
    livePillBounds = lockPillBounds = devicePillBounds = {};

    // 1. Engine LIVE / OFFLINE pill (exact padding math so text never clips)
    {
        const juce::String stateTxt = telemetry.live ? "LIVE" : "OFFLINE";
        const auto font = Theme::ui (11.0f, true).withExtraKerningFactor (0.05f);
        const int txtW = textWidthPx (font, stateTxt);
        const int pillW = 10 + 8 + 6 + txtW + 12;
        livePillBounds = area.removeFromLeft (pillW).withSizeKeepingCentre (pillW, pillH);
        const auto pf = livePillBounds.toFloat().reduced (0.5f);
        const auto stateCol = telemetry.live ? t.meterLow : t.meterMid;

        g.setColour (stateCol.withAlpha (hoverLive ? 0.22f : 0.13f));
        g.fillRoundedRectangle (pf, pillR);
        g.setColour (stateCol.withAlpha (hoverLive ? 0.60f : 0.38f));
        g.drawRoundedRectangle (pf, pillR, 1.0f);

        auto inner = livePillBounds;
        inner.removeFromLeft (10);
        g.setColour (stateCol);
        g.fillEllipse (inner.removeFromLeft (8).withSizeKeepingCentre (7, 7).toFloat());
        inner.removeFromLeft (6);
        inner.removeFromRight (8);
        g.setFont (font);
        g.setColour (telemetry.live ? t.text : stateCol);
        g.drawText (stateTxt, inner, juce::Justification::centredLeft, false);
    }

    area.removeFromLeft (8);

    // 2. Engine CPU load capsule (matching 26 px pill height)
    if (telemetry.live && area.getWidth() > 140)
    {
        const auto lblFont = Theme::ui (10.5f, true).withExtraKerningFactor (0.04f);
        const auto valFont = Theme::mono (11.0f);
        const juce::String pctTxt = juce::String (juce::jlimit (0, 999, telemetry.cpuPercent)) + "%";
        const int cpuLblW = textWidthPx (lblFont, "CPU");
        const int pctW    = juce::jmax (30, textWidthPx (valFont, pctTxt));
        constexpr int barW = 44;
        const int cellW = 10 + cpuLblW + 8 + barW + 8 + pctW + 10;

        auto cpuPill = area.removeFromLeft (cellW).withSizeKeepingCentre (cellW, pillH);
        const auto cf = cpuPill.toFloat().reduced (0.5f);
        g.setColour (t.selBg);
        g.fillRoundedRectangle (cf, pillR);
        g.setColour (t.line.interpolatedWith (t.controlEdge, 0.28f));
        g.drawRoundedRectangle (cf, pillR, 1.0f);

        auto inner = cpuPill;
        inner.removeFromLeft (10);
        g.setFont (lblFont);
        g.setColour (t.textDim);
        g.drawText ("CPU", inner.removeFromLeft (cpuLblW), juce::Justification::centredLeft, false);
        inner.removeFromLeft (8);

        auto barTrack = inner.removeFromLeft (barW).withSizeKeepingCentre (barW, 6).toFloat();
        g.setColour (t.well);
        g.fillRoundedRectangle (barTrack, 3.0f);
        g.setColour (t.line);
        g.drawRoundedRectangle (barTrack.reduced (0.5f), 3.0f, 1.0f);

        const float frac = juce::jlimit (0.0f, 1.0f, (float) telemetry.cpuPercent / 100.0f);
        if (frac > 0.01f)
        {
            const auto loadCol = telemetry.cpuPercent >= 85 ? t.meterHigh
                               : telemetry.cpuPercent >= 65 ? t.meterMid
                                                            : t.meterLow;
            g.setColour (loadCol);
            g.fillRoundedRectangle (barTrack.reduced (1.0f).withWidth (juce::jmax (2.5f, (barTrack.getWidth() - 2.0f) * frac)), 2.5f);
        }

        inner.removeFromLeft (8);
        inner.removeFromRight (8);
        g.setFont (valFont);
        g.setColour (telemetry.cpuPercent >= 85 ? t.meterHigh : t.text);
        g.drawText (pctTxt, inner, juce::Justification::centredLeft, false);

        area.removeFromLeft (8);
    }

    // 3. Right side of StatusBar (just left of StatusDisplay): clickable Remote Service chips
    serviceBounds.assign (services.size(), {});
    if (! services.empty() && area.getWidth() > 140)
    {
        const auto nameFont   = Theme::ui (11.0f, true);
        const auto detailFont = Theme::mono (10.5f);

        if (reservedRight > 20)
        {
            g.setColour (t.line);
            g.fillRect (area.getRight() + 7, area.getCentreY() - 8, 1, 16);
        }

        for (int i = (int) services.size(); --i >= 0;)
        {
            const auto& s = services[(size_t) i];
            const int nw = textWidthPx (nameFont, s.label);
            const int fullDw = s.detail.isNotEmpty() ? textWidthPx (detailFont, s.detail) : 0;
            const int dw = juce::jmin (140, fullDw);
            const int chipW = 10 + 7 + 6 + nw + (dw > 0 ? 6 + dw : 0) + 11;
            if (chipW > area.getWidth() - 90)
                break;

            auto chip = area.removeFromRight (chipW).withSizeKeepingCentre (chipW, pillH);
            serviceBounds[(size_t) i] = chip;
            area.removeFromRight (8);

            const bool hot = (hoveredService == i);
            const auto cf = chip.toFloat().reduced (0.5f);
            g.setColour (hot ? (t.dark ? t.raised : t.selBg.darker (0.04f)) : t.selBg);
            g.fillRoundedRectangle (cf, pillR);
            g.setColour (t.line.interpolatedWith (t.controlEdge, hot ? 0.75f : 0.32f));
            g.drawRoundedRectangle (cf, pillR, 1.0f);

            const auto dotCol = s.state == ServiceState::Running ? t.meterLow
                              : s.state == ServiceState::Error   ? t.mute
                                                                 : t.meterMid;
            auto inner = chip;
            inner.removeFromLeft (10);
            g.setColour (dotCol);
            g.fillEllipse (inner.removeFromLeft (7).withSizeKeepingCentre (6, 6).toFloat());
            inner.removeFromLeft (6);

            g.setFont (nameFont);
            g.setColour (t.text);
            g.drawText (s.label, inner.removeFromLeft (nw), juce::Justification::centredLeft, false);

            if (dw > 0)
            {
                inner.removeFromLeft (6);
                inner.removeFromRight (9);
                g.setFont (detailFont);
                g.setColour (s.state == ServiceState::Error ? (t.dark ? juce::Colour (0xffff8589) : t.mute) : t.textDim);
                g.drawText (s.detail, inner, juce::Justification::centredLeft, dw < fullDw);
            }
        }
    }

    // 4. Optional status badges (LOCKED, REC, Plugin Scan, Toast Note) with exact padding so full text fits
    auto drawBadge = [&] (const juce::String& text, juce::Colour accentCol, bool monoText = false,
                          juce::Rectangle<int>* outBounds = nullptr, bool hovered = false)
    {
        if (text.isEmpty() || area.getWidth() < 80)
            return;
        const auto f = monoText ? Theme::mono (11.0f) : Theme::ui (11.0f, true);
        const int txtW = textWidthPx (f, text);
        const int naturalW = 10 + 7 + 6 + txtW + 12;
        const int w = juce::jmin (naturalW, area.getWidth());
        auto pill = area.removeFromLeft (w).withSizeKeepingCentre (w, pillH);
        if (outBounds != nullptr)
            *outBounds = pill;
        area.removeFromLeft (8);

        const auto pf = pill.toFloat().reduced (0.5f);
        g.setColour (accentCol.withAlpha (hovered ? 0.22f : 0.14f));
        g.fillRoundedRectangle (pf, pillR);
        g.setColour (accentCol.withAlpha (hovered ? 0.65f : 0.42f));
        g.drawRoundedRectangle (pf, pillR, 1.0f);

        auto inner = pill;
        inner.removeFromLeft (10);
        g.setColour (accentCol);
        g.fillEllipse (inner.removeFromLeft (7).withSizeKeepingCentre (6, 6).toFloat());
        inner.removeFromLeft (6);
        inner.removeFromRight (9);
        g.setFont (f);
        g.setColour (t.text);
        g.drawText (text, inner, juce::Justification::centredLeft, w < naturalW);
    };

    if (telemetry.deviceBadge.isNotEmpty())
        drawBadge (telemetry.deviceBadge, t.mute, false, &devicePillBounds, hoverDevice);
    if (telemetry.locked)
        drawBadge ("LOCKED", t.accent, false, &lockPillBounds, hoverLock);
    if (telemetry.recBadge.isNotEmpty())
        drawBadge (telemetry.recBadge, t.mute, true);
    if (telemetry.scanBadge.isNotEmpty())
        drawBadge (telemetry.scanBadge, t.accent, false);

    if (telemetry.noteText.isNotEmpty() && area.getWidth() > 90)
    {
        const auto noteFont = Theme::ui (11.5f);
        const int txtW = textWidthPx (noteFont, telemetry.noteText);
        const int naturalW = 11 + 6 + 7 + txtW + 14;
        const int w = juce::jmin (naturalW, area.getWidth());
        auto pill = area.removeFromLeft (w).withSizeKeepingCentre (w, pillH);
        const auto pf = pill.toFloat().reduced (0.5f);
        g.setColour (t.selBg);
        g.fillRoundedRectangle (pf, pillR);
        g.setColour (t.accent.withAlpha (0.58f));
        g.drawRoundedRectangle (pf, pillR, 1.0f);

        auto inner = pill;
        inner.removeFromLeft (11);
        g.setColour (t.accent);
        g.fillEllipse (inner.removeFromLeft (6).withSizeKeepingCentre (6, 6).toFloat());
        inner.removeFromLeft (7);
        inner.removeFromRight (10);
        g.setFont (noteFont);
        g.setColour (t.text);
        g.drawText (telemetry.noteText, inner, juce::Justification::centredLeft, w < naturalW);
    }
}

int StatusBar::hitTestService (juce::Point<int> p) const
{
    for (int i = 0; i < (int) serviceBounds.size() && i < (int) services.size(); ++i)
        if (! serviceBounds[(size_t) i].isEmpty() && serviceBounds[(size_t) i].expanded (2, 3).contains (p))
            return i;
    return -1;
}

void StatusBar::mouseMove (const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    const int nextSvc = hitTestService (pos);
    const bool nextLive = ! livePillBounds.isEmpty() && livePillBounds.expanded (2, 3).contains (pos);
    const bool nextLock = ! lockPillBounds.isEmpty() && lockPillBounds.expanded (2, 3).contains (pos);
    const bool nextDevice = ! devicePillBounds.isEmpty() && devicePillBounds.expanded (2, 3).contains (pos);

    if (nextSvc != hoveredService || nextLive != hoverLive || nextLock != hoverLock || nextDevice != hoverDevice)
    {
        hoveredService = nextSvc;
        hoverLive = nextLive;
        hoverLock = nextLock;
        hoverDevice = nextDevice;
        setTooltip (hoverDevice ? "A device a strip or bus uses dropped out. OpenMix reconnects it as soon as Windows sees it again; "
                                  "click to restart the audio engine now." : juce::String());
        repaint();
    }

    setMouseCursor ((hoveredService >= 0 || hoverLive || hoverLock || hoverDevice)
                        ? juce::MouseCursor::PointingHandCursor
                        : juce::MouseCursor::NormalCursor);
}

void StatusBar::mouseExit (const juce::MouseEvent&)
{
    if (hoveredService >= 0 || hoverLive || hoverLock || hoverDevice)
    {
        hoveredService = -1;
        hoverLive = hoverLock = hoverDevice = false;
        repaint();
    }
    setMouseCursor (juce::MouseCursor::NormalCursor);
}

void StatusBar::mouseUp (const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    if (! livePillBounds.isEmpty() && livePillBounds.expanded (2, 3).contains (pos))
    {
        if (onEngineClicked) onEngineClicked();
        return;
    }
    if (! lockPillBounds.isEmpty() && lockPillBounds.expanded (2, 3).contains (pos))
    {
        if (onLockClicked) onLockClicked();
        return;
    }
    if (! devicePillBounds.isEmpty() && devicePillBounds.expanded (2, 3).contains (pos))
    {
        if (onDeviceClicked) onDeviceClicked();
        return;
    }
    const int idx = hitTestService (pos);
    if (idx >= 0 && onServiceClicked)
        onServiceClicked (services[(size_t) idx].id, serviceBounds[(size_t) idx]);
}

//==============================================================================
// MainComponent

MainComponent::MainComponent()
{
    const auto session = Session::load();
    const bool firstRun = session == nullptr;

    if (session != nullptr)
        Theme::setDark (session->getStringAttribute ("theme", "dark") != "light");

    // Appearance & typography preferences (AppSettings).
    Theme::setDeskFolded (AppSettings::get().deskFolded());
    Fonts::setModernFontEnabled (AppSettings::get().modernFont());
    Fonts::setSmoothAntiAliasing (AppSettings::get().smoothFontAA());
    applyTheme();

    engine.setPluginSandboxEnabled (AppSettings::get().pluginSandboxEnabled());
    engine.setLowLatencyExternalIo (AppSettings::get().lowLatencyExternalIo());
    engine.start (session != nullptr ? session->getChildByName ("DEVICESETUP") : nullptr);

    // Crash guard: this marker exists only while plugins are being restored. If it's still
    // there at startup, a plugin crashed OpenMix last time, so start without plugins.
    const auto sessionFile = Session::getFile();
    const auto restoreMarker = sessionFile.getSiblingFile ("restoring-plugins.lock");
    bool safeMode = false;

    if (session != nullptr)
    {
        safeMode = restoreMarker.existsAsFile();
        if (safeMode)
            sessionFile.copyFileTo (sessionFile.getSiblingFile ("session-before-crash.xml"));

        sessionFile.getParentDirectory().createDirectory();
        restoreMarker.create();
        Session::apply (*session, engine, ! safeMode);
        restoreMarker.deleteFile();

        // First launch after adding the temporary reserved virtual-cable strip: show it unless the
        // user has already saved a session that knows about it (and could have chosen to hide it).
        if (! session->getBoolAttribute ("virtualCableMigrated", false))
            engine.setVirtualCableStripActive (true);
    }

    if (safeMode)
        juce::MessageManager::callAsync ([backup = sessionFile.getSiblingFile ("session-before-crash.xml")]
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Started without plugins",
                "OpenMix closed unexpectedly while loading your plugins last time, so it started without them.\n\n"
                "Your previous setup, with plugins, is saved here:\n" + backup.getFullPathName()
                + "\n\nAdd plugins back one at a time to find the one that crashes.");
        });

    if (firstRun)
    {
        const int numInputs = engine.getActiveInputNames().size();
        for (int s = 0; s < kNumUserStrips; ++s)
        {
            if (s < numInputs)
                engine.getStrip (s).inputChannel.store (s);
            else
                engine.setStripSourceNone (s);
        }
    }

    setFocusContainerType (FocusContainerType::keyboardFocusContainer);

    // The window itself holds focus at start (no ring), so the first Tab has somewhere to
    // start from; keyPressed() then moves it to the first control.
    setWantsKeyboardFocus (true);
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)]
    {
        if (safe != nullptr && safe->isShowing())
            safe->grabKeyboardFocus();
    });

    statusDisplay.onClick = [this] { showAudioSettings(); };
    addAndMakeVisible (statusDisplay);
    statusBar.onEngineClicked = [this] { showAudioSettings(); };
    statusBar.onDeviceClicked = [this]
    {
        restartAudioEngine (true);
        engine.maintainSources();
        for (auto& s : console->strips) s->refreshDevice();
        for (auto& b : console->buses)  b->refreshDevice();
        updateStatus();
    };
    statusBar.onLockClicked = [this]
    {
        AppSettings::get().setLockControls (false);
        applyLock();
        showNote ("Controls unlocked");
    };
    statusBar.onServiceClicked = [this] (const juce::String& id, juce::Rectangle<int> chipBounds)
    {
        if (id == "Phone")
        {
            const int port = remoteServer.isRunning() ? remoteServer.getPort() : AppSettings::get().wsPort();
            const auto urls = RemoteServer::getReachableUrls (port);
            auto panel = std::make_unique<PhoneRemotePanel> (
                urls, remoteServer.isRunning(), port,
                [this] { showSettings (SettingsPanel::Tab::Remote); });
            juce::CallOutBox::launchAsynchronously (std::move (panel), getLocalArea (&statusBar, chipBounds), this);
        }
        else
        {
            showSettings (SettingsPanel::Tab::Remote);
        }
    };

    // Window buttons (the header is the window's title bar).
    minimiseDot.onClick = [this] { if (auto* w = window()) w->setMinimised (true); };
    maximiseDot.onClick = [this] { toggleMaximised(); };
    closeDot.onClick = [this] { if (auto* w = window()) w->closeButtonPressed(); };
    for (auto* d : { &minimiseDot, &maximiseDot, &closeDot })
        addAndMakeVisible (*d);

    // Menu bar: Mixer / View / Setup, framed toolbar menu pills with chevrons.
    for (auto* b : { &mixerMenuButton, &viewMenuButton, &setupMenuButton })
    {
        b->getProperties().set ("menubar", true);
        makeClickable (*b);
        addAndMakeVisible (*b);
    }
    mixerMenuButton.setTooltip ("Add strips and buses, scenes, hotkeys.");
    mixerMenuButton.onClick = [this] { showMixerMenu(); };
    viewMenuButton.setTooltip ("Soundboard, light or dark theme, fold the desk.");
    viewMenuButton.onClick = [this] { showViewMenu(); };
    setupMenuButton.setTooltip ("Audio device, settings, hotkeys, recordings folder.");
    setupMenuButton.onClick = [this] { showSetupMenu(); };

    // Scene stepper: previous / picker / next, Store (update the current scene), New.
    scenePrevButton.setTitle ("Previous scene");
    scenePrevButton.setTooltip ("Switch to the previous scene.");
    scenePrevButton.onClick = [this] { stepScene (-1); };
    sceneNextButton.setTitle ("Next scene");
    sceneNextButton.setTooltip ("Switch to the next scene.");
    sceneNextButton.onClick = [this] { stepScene (1); };
    sceneStoreButton.setTooltip ("Store the current mix into the selected scene.");
    sceneStoreButton.onClick = [this] { saveScene (engine.currentScene); };
    sceneNewButton.setTooltip ("Save the current mix as a new scene.");
    sceneNewButton.onClick = [this] { saveScene (-1); };
    for (auto* b : { &scenePrevButton, &sceneNextButton, &sceneStoreButton, &sceneNewButton })
    {
        makeClickable (*b);
        addAndMakeVisible (*b);
    }

    // Bottom status bar: device / rate / buffer / engine CPU / LIVE.
    addAndMakeVisible (statusBar);


    fixButton.onClick = [this] { showAudioSettings(); };
    makeButtonVariant (fixButton, "primary");
    addChildComponent (fixButton);

    console = std::make_unique<ConsoleContent> (engine);
    console->onSizeChanged = [this] { if (! getBounds().isEmpty()) resized(); };
    consoleView.setViewedComponent (console.get(), false);
    applyLock();
    juce::Desktop::getInstance().addFocusChangeListener (this);
    StripView::onPasteStep = [this] (const juce::Array<int>& strips, bool) { history.offer (captureMixText (strips)); };

    // Desk-wide hooks: routing glow on hover, the Undo toast, the value bubble.
    addChildComponent (toast);
    addChildComponent (bubble);
    addChildComponent (hint);
    DeskEvents::repaintDesk = [this]
    {
        for (auto& s : console->strips) if (s->isVisible()) s->repaint();
        for (auto& b : console->buses)  if (b->isVisible()) b->repaint();
    };
    DeskEvents::toast = [this] (const juce::String& text, std::function<void()> undo)
    {
        toast.show (text, std::move (undo), { getWidth() / 2, statusBar.getY() - 10 });
    };
    DeskEvents::valueBubble = [this] (juce::Component&, const juce::String& text)
    {
        if (text.isEmpty())
            bubble.setVisible (false);
        else
            bubble.show (text, getLocalPoint (nullptr, juce::Desktop::getMousePosition()));
    };
    if (AppSettings::get().floatingValue ("hintsShown") != "1")
        juce::Timer::callAfterDelay (1500, [safe = juce::Component::SafePointer<MainComponent> (this)]
        {
            if (safe != nullptr)
                safe->showFirstRunHints();
        });
    consoleView.setScrollBarsShown (false, false, true, true);
    consoleView.setScrollBarThickness (0);
    addAndMakeVisible (consoleView);

    engine.getDeviceManager().addChangeListener (this);
    engine.getScanner().addChangeListener (this);
    engine.getScanner().startScan();   // background, crash-safe; only new or changed plugins

    // Talkback: on while the button is held (or the Talkback hotkey).
    makeLamp (talkButton, "solokey");
    talkButton.setClickingTogglesState (false);
    talkButton.setTitle ("Talkback");
    talkButton.setTooltip ("Hold to talk to the buses picked in each bus's menu (Talkback goes to this bus). "
                           "The talkback mic is set in a strip's menu.");
    talkButton.onStateChange = [this]
    {
        const bool down = talkButton.isDown();
        if (down != talkHeld)
        {
            talkHeld = down;
            engine.talkbackOn.store (down);
        }
        talkButton.setToggleState (engine.talkbackOn.load(), juce::dontSendNotification);
    };
    addChildComponent (talkButton);
    talkButton.setVisible (engine.talkbackStrip.load() >= 0);

    // Creator tools in the header
    makeLamp (recordButton, "mute");
    recordButton.setClickingTogglesState (false);
    recordButton.onClick = [this] { toggleRecording(); };
    recordButton.onSecondary = [this] { showRecordMenu(); };
    addAndMakeVisible (recordButton);

    recordMenuButton.setTitle ("Recording options");
    recordMenuButton.setTooltip ("What to record, the replay buffer, and the recordings folder.");
    recordMenuButton.onClick = [this] { showRecordMenu(); };
    addAndMakeVisible (recordMenuButton);

    replayButton.onClick = [this] { saveReplay(); };
    makeClickable (replayButton);
    addAndMakeVisible (replayButton);

    makeLamp (soundboardButton, "key");
    soundboardButton.setClickingTogglesState (false);
    soundboardButton.setButtonText ("Sidebar");
    soundboardButton.setTitle ("Show the sidebar");
    soundboardButton.setTooltip ("Show or hide the sidebar on the right (Ctrl+B): the soundboard, eight pads you can play into any bus.");
    soundboardButton.onClick = [this] { setSidebarShown (! sidebarView.isVisible()); };
    addAndMakeVisible (soundboardButton);

    makeLamp (foldButton, "key");
    foldButton.setClickingTogglesState (false);
    foldButton.setTitle ("Fold the desk");
    foldButton.setTooltip ("Fold every strip and bus down to its fader, meter, name and mute (Ctrl+Shift+F). Click again to unfold.");
    foldButton.onClick = [this] { setDeskFolded (! Theme::isDeskFolded()); };
    foldButton.setToggleState (Theme::isDeskFolded(), juce::dontSendNotification);

    // Floating windows left open last time come back.
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)]
    {
        if (safe == nullptr)
            return;
        if (AppSettings::get().floatingValue ("mini_open") == "1")   safe->setFloatingShown (FloatingMetersView::Kind::Mini, true);
        if (AppSettings::get().floatingValue ("meters_open") == "1") safe->setFloatingShown (FloatingMetersView::Kind::BigMeters, true);
    });
    addAndMakeVisible (foldButton);
    console->soundboard.onChanged = [this] { Session::save (engine); };
    console->soundboard.onOpenBrowser = [this] (int pad, int page) { showSoundboardBrowser (pad, page); };
    console->soundboard.onDropMediaTrack = [this] (const juce::String& trackId, int padIndex)
    {
        auto& mp = engine.getMediaPlayer();
        if (const auto tr = mp.getTrack (trackId))
        {
            juce::String err;
            if (mp.sendSliceToSoundboard (trackId, MediaPlayer::effectiveTrimStart (*tr),
                                          MediaPlayer::effectiveTrimEnd (*tr),
                                          engine.getSoundboard(), padIndex, err))
            {
                console->soundboard.refresh();
                Session::save (engine);
            }
            else if (err.isNotEmpty())
            {
                showNote (err);
            }
        }
    };
    mediaPanel = std::make_unique<MediaPlayerPanel> (engine);
    mediaPanel->onChanged = [this] { Session::save (engine); };
    mediaPanel->onSoundboardModified = [this] { console->soundboard.refresh(); Session::save (engine); };
    engine.getMediaPlayer().onError = [this] (const juce::String& msg) { showNote (msg); };
    miniMediaBar = std::make_unique<MiniNowPlayingBar> (engine, [this] { sidebarView.setActiveTab (1); });

    sidebarView.setViewedComponent (&sidebar, false);
    sidebarView.setScrollBarsShown (false, false, true, false);
    sidebarView.setScrollBarThickness (0);
    sidebarView.setMediaContent (mediaPanel.get(), miniMediaBar.get());
    sidebarView.isMediaPlayingFn = [this] { return engine.getMediaPlayer().isPlaying(); };
    sidebarView.onTabChanged = [this] (int tab)
    {
        AppSettings::get().setFloatingValue ("sidebar_tab", juce::String (tab));
        resized();
    };
    sidebarView.onWidthChanged = [this] { resized(); };
    sidebarView.setActiveTab (AppSettings::get().floatingValue ("sidebar_tab").getIntValue());
    addChildComponent (sidebarView);
    // Sidebar sections. The soundboard and scenes show at first; right-click a title for the rest.
    sidebarHooks.recallScene = [this] (int i) { recallScene (i); };
    sidebarHooks.storeScene  = [this] (int i) { saveScene (i); };
    sidebarHooks.renameScene = [this] (int i) { renameScene (i); };
    sidebarHooks.deleteScene = [this] (int i) { deleteScene (i); };
    sidebarHooks.newScene    = [this] { saveScene (-1); };
    sidebarHooks.moveScene   = [this] (int from, int to) { moveScene (from, to); };
    sidebarHooks.toggleRecording = [this] { toggleRecording(); };
    sidebarHooks.showRecordMenu  = [this] { showRecordMenu(); };
    sidebarHooks.saveReplay  = [this] { saveReplay(); };
    sidebarHooks.openSoundboardBrowser = [this] { showSoundboardBrowser (-1, console->soundboard.getPage()); };
    sidebarHooks.onSoundboardChanged   = [this] { console->soundboard.refresh(); Session::save (engine); };
    sidebarHooks.analysisFor = [this] (int b) -> std::shared_ptr<BusAnalysis>
    {
        return juce::isPositiveAndBelow (b, kNumBuses) ? console->buses[(size_t) b]->getAnalysis() : nullptr;
    };
    sidebarHooks.giveAppAStrip = [this] (const juce::String& exe) { giveAppAStrip (exe); };
    sidebarHooks.editHotkeys = [this] { showHotkeys(); };
    sidebarHooks.stripNames  = [this] { return stripNames(); };
    sidebarHooks.sceneNames  = [this] { return sceneNames(); };

    // Migrate default sidebar from Scenes to Soundboard Browser once for existing users.
    if (AppSettings::get().floatingValue ("sidebar_v2_browser").isEmpty())
    {
        AppSettings::get().setFloatingValue ("sidebar_v2_browser", "1");
        const auto prevShown = AppSettings::get().floatingValue ("sidebar_shown");
        if (prevShown == "soundboard,scenes" || prevShown == "scenes")
            AppSettings::get().setFloatingValue ("sidebar_shown", prevShown == "scenes" ? "browser" : "soundboard,browser");
    }

    sidebar.onLayoutChanged = [this] { resized(); };
    console->soundboard.setSidebarMode (true);
    sidebar.addSection ("soundboard", "Soundboard", console->soundboard,
                        [this] (int w) { return console->soundboard.preferredHeight (w); }, AppSettings::get().soundboardShown());
    auto addPanel = [this] (const char* id, const char* title, std::unique_ptr<SidebarPanel> p, bool shown)
    {
        p->onHeightChanged = [this] { resized(); };
        auto* raw = p.get();
        sidebar.addSection (id, title, *raw, [raw] (int w) { return raw->preferredHeight (w); }, shown);
        sidebarPanels.push_back (std::move (p));
    };
    addPanel ("browser",  "Soundboard browser", std::make_unique<SoundboardBrowserPanel> (engine, sidebarHooks), true);
    addPanel ("scenes",   "Scenes",             std::make_unique<ScenesPanel>            (engine, sidebarHooks), false);
    addPanel ("recorder", "Recorder",       std::make_unique<RecorderPanel>    (engine, sidebarHooks), false);
    addPanel ("routing",  "Routing",        std::make_unique<RoutingGrid>      (engine, sidebarHooks), false);
    addPanel ("loudness", "Loudness",       std::make_unique<LoudnessPanel>    (engine, sidebarHooks), false);
    addPanel ("miccheck", "Mic check",      std::make_unique<MicCheckPanel>    (engine, sidebarHooks), false);
    addPanel ("apps",     "Apps",           std::make_unique<AppsPanel>        (engine, sidebarHooks), false);
    addPanel ("notes",    "Notes",          std::make_unique<NotesPanel>       (engine, sidebarHooks), false);
    addPanel ("hotkeys",  "Hotkeys",        std::make_unique<HotkeysPanelSide> (engine, sidebarHooks, hotkeys), false);
    setGpuRendering (AppSettings::get().floatingValue ("gpu") != "0");

    makeLamp (updateButton, "accent");
    updateButton.setToggleState (true, juce::dontSendNotification);
    updateButton.setClickingTogglesState (false);
    updateButton.onClick = [this] { showUpdateDialog(); };
    addChildComponent (updateButton);
    updater.onUpdateAvailable = [this] (const UpdateReleaseInfo& info)
    {
        latestUpdate = info;
        updateButton.setButtonText ("Update: " + info.version);
        updateButton.setTooltip ("OpenMix " + info.version + " is available. Click to view release notes and install.");
        if (! updateButton.isVisible())
            showNote ("OpenMix " + info.version + " is available. Click Update in the top bar to install.");
        updateButton.setVisible (true);
        if (auto* sp = dynamic_cast<SettingsPanel*> (settingsPanelRef.getComponent()))
            sp->setUpdateStatus ("Update " + info.version + " is ready to install.", true, info.version);
        resized();
    };
    updater.onCheckFinished = [this] (bool hasUpdate, const UpdateReleaseInfo& info, const juce::String& error)
    {
        auto* sp = dynamic_cast<SettingsPanel*> (settingsPanelRef.getComponent());
        if (error.isNotEmpty())
        {
            if (sp != nullptr)
                sp->setUpdateStatus (error, latestUpdate.isValid(), latestUpdate.version);
            else
                showNote ("Update check failed: " + error);
            return;
        }
        if (! hasUpdate)
        {
            const auto msg = "Up to date (v" + juce::String (JUCE_APPLICATION_VERSION_STRING)
                           + (info.version.isNotEmpty() ? ", latest " + info.version : "") + ").";
            if (sp != nullptr)
                sp->setUpdateStatus (msg, false, {});
            else
                showNote (msg);
        }
    };
    if (AppSettings::get().checkForUpdates())
        updater.checkInBackground (false);

    remoteServer.onRecord = [this] (bool on) { if (on != engine.getRecorder().isRecording()) toggleRecording(); };
    remoteServer.onSaveReplay = [this] { saveReplay(); };
    remoteServer.onRecallScene = [this] (int index) { recallScene (index); };
    applyRemote();

    obsClient.onStatusChanged = [this]
    {
        updateStatus();
    };
    obsClient.onStreamStateChanged = [this] (bool streaming)
    {
        if (! AppSettings::get().obsAutoDmca())
            return;
        auto& mp = engine.getMediaPlayer();
        if (streaming)
        {
            if (! obsStreamOverrodeDmca)
            {
                dmcaBeforeObsStream = mp.dmcaSafe.load();
                obsStreamOverrodeDmca = true;
            }
            if (! mp.dmcaSafe.load())
            {
                mp.dmcaSafe.store (true);
                if (mediaPanel != nullptr) mediaPanel->refresh();
                showNote ("OBS live: DMCA Safe enabled on virtual B buses");
            }
        }
        else if (obsStreamOverrodeDmca)
        {
            obsStreamOverrodeDmca = false;
            mp.dmcaSafe.store (dmcaBeforeObsStream);
            if (mediaPanel != nullptr) mediaPanel->refresh();
            showNote (dmcaBeforeObsStream ? "OBS stream stopped" : "OBS stream stopped: DMCA Safe restored off");
        }
    };
    obsClient.onObsSceneChanged = [this] (const juce::String& sceneName)
    {
        if (! AppSettings::get().obsSyncScenes())
            return;
        for (int i = 0; i < (int) engine.scenes.size(); ++i)
        {
            if (engine.scenes[(size_t) i].name.equalsIgnoreCase (sceneName) && engine.currentScene != i)
            {
                recallScene (i);
                break;
            }
        }
    };
    applyObs();

    // Scenes and global hotkeys
    sceneButton.setTooltip ("Scenes: saved mixes (levels, mutes, sends, processing) you can switch between.");
    sceneButton.onClick = [this] { showSceneMenu(); };
    addAndMakeVisible (sceneButton);
    updateSceneButton();

    mediaKeys.onCommand = [this] (WindowsMediaKeys::Command cmd) { handleMediaTransport (cmd); };
    hotkeys.onAction = [this] (const GlobalHotkeys::Binding& b, bool down) { handleHotkey (b, down); };
    hotkeys.onMediaKey = [this] (GlobalHotkeys::MediaKey mk)
    {
        using C = WindowsMediaKeys::Command;
        switch (mk)
        {
            case GlobalHotkeys::MediaKey::PlayPause:
                handleMediaTransport (engine.getMediaPlayer().isPlaying() ? C::Pause : C::Play);
                break;
            case GlobalHotkeys::MediaKey::Next: handleMediaTransport (C::Next); break;
            case GlobalHotkeys::MediaKey::Prev: handleMediaTransport (C::Previous); break;
            case GlobalHotkeys::MediaKey::Stop: handleMediaTransport (C::Stop); break;
        }
    };
    hotkeys.load();
    applyMediaKeys();
    applyReplaySettings();
    updateRecordButton();

    changeListenerCallback (&engine.getDeviceManager());
    startTimerHz (30);

    setSize (1520, 968);
}

MainComponent::~MainComponent()
{
    setGpuRendering (false);   // before anything it paints goes away
    juce::Desktop::getInstance().removeFocusChangeListener (this);
    StripView::onPasteStep = nullptr;
    DeskEvents::repaintDesk = nullptr;
    DeskEvents::toast = nullptr;
    DeskEvents::valueBubble = nullptr;
    engine.getRecorder().stop();
    stopTimer();
    engine.getScanner().removeChangeListener (this);
    engine.getDeviceManager().removeChangeListener (this);
    Session::save (engine);
    Session::flush();

    // Close plugin editors and floating dialogs before the engine (and the plugins) go away.
    if (soundboardBrowserWindow != nullptr)
        delete soundboardBrowserWindow.getComponent();
    consoleView.setViewedComponent (nullptr, false);
    console.reset();
}

//==============================================================================

void MainComponent::applyTheme()
{
    if (auto* laf = dynamic_cast<OpenMixLookAndFeel*> (&juce::LookAndFeel::getDefaultLookAndFeel()))
        laf->applyPalette();

    if (auto* window = dynamic_cast<juce::DocumentWindow*> (getTopLevelComponent()))
    {
        window->setBackgroundColour (Theme::p().window);
        window->repaint();
    }

    if (soundboardBrowserWindow != nullptr)
    {
        soundboardBrowserWindow->setBackgroundColour (Theme::p().window);
        soundboardBrowserWindow->sendLookAndFeelChange();
        soundboardBrowserWindow->repaint();
    }

    for (auto* ref : { settingsPanelRef.getComponent(), routingPanelRef.getComponent() })
    {
        if (ref != nullptr)
        {
            if (auto* dlg = ref->findParentComponentOfClass<juce::DialogWindow>())
            {
                dlg->setBackgroundColour (Theme::p().window);
                dlg->sendLookAndFeelChange();
                dlg->repaint();
            }
        }
    }

    sendLookAndFeelChange();
    repaint();
}

void MainComponent::toggleTheme()
{
    Theme::setDark (! Theme::isDark());
    applyTheme();
    Session::save (engine);
}

namespace
{
class AudioSettingsPanel : public juce::Component, private juce::ChangeListener
{
public:
    explicit AudioSettingsPanel (MixerEngine& e)
        : dm (e.getDeviceManager())
    {
        setFocusContainerType (FocusContainerType::keyboardFocusContainer);
        content.setFocusContainerType (FocusContainerType::keyboardFocusContainer);
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (false, false, true, false);
        viewport.setScrollBarThickness (0);
        addAndMakeVisible (viewport);

        rescanButton.setTooltip ("Rescan for newly connected audio interfaces or USB devices.");
        rescanButton.onClick = [this]
        {
            if (auto* t = dm.getCurrentDeviceTypeObject())
                t->scanForDevices();
            rebuildFromDevice();
        };
        makeClickable (rescanButton);
        content.addAndMakeVisible (rescanButton);

        outputBox.setTitle ("Audio output device");
        outputBox.onChange = [this]
        {
            if (rebuilding) return;
            auto setup = dm.getAudioDeviceSetup();
            const int id = outputBox.getSelectedId();
            setup.outputDeviceName = (id <= 1 || ! juce::isPositiveAndBelow (id - 2, outputNames.size()))
                                       ? juce::String() : outputNames[id - 2];
            applySetup (setup);
        };
        makeClickable (outputBox);
        content.addAndMakeVisible (outputBox);

        inputBox.setTitle ("Audio input device");
        inputBox.onChange = [this]
        {
            if (rebuilding) return;
            auto setup = dm.getAudioDeviceSetup();
            const int id = inputBox.getSelectedId();
            setup.inputDeviceName = (id <= 1 || ! juce::isPositiveAndBelow (id - 2, inputNames.size()))
                                      ? juce::String() : inputNames[id - 2];
            applySetup (setup);
        };
        makeClickable (inputBox);
        content.addChildComponent (inputBox);

        rateBox.setTitle ("Sample rate");
        rateBox.onChange = [this]
        {
            if (rebuilding) return;
            const int idx = rateBox.getSelectedId() - 1;
            if (! juce::isPositiveAndBelow (idx, sampleRates.size())) return;
            auto setup = dm.getAudioDeviceSetup();
            setup.sampleRate = sampleRates[idx];
            applySetup (setup);
        };
        makeClickable (rateBox);
        content.addAndMakeVisible (rateBox);

        bufferBox.setTitle ("Audio buffer size");
        bufferBox.onChange = [this]
        {
            if (rebuilding) return;
            const int idx = bufferBox.getSelectedId() - 1;
            if (! juce::isPositiveAndBelow (idx, bufferSizes.size())) return;
            auto setup = dm.getAudioDeviceSetup();
            setup.bufferSize = bufferSizes[idx];
            applySetup (setup);
        };
        makeClickable (bufferBox);
        content.addAndMakeVisible (bufferBox);

        testButton.setTooltip ("Play a short test tone on the active output.");
        testButton.onClick = [this] { dm.playTestSound(); };
        makeClickable (testButton);
        content.addAndMakeVisible (testButton);

        controlPanelButton.setTooltip ("Open this driver's control panel (e.g. ASIO buffer / clock settings).");
        controlPanelButton.onClick = [this]
        {
            if (auto* dev = dm.getCurrentAudioDevice())
                dev->showControlPanel();
        };
        makeClickable (controlPanelButton);
        content.addChildComponent (controlPanelButton);

        dm.addChangeListener (this);
        rebuildFromDevice();
    }

    ~AudioSettingsPanel() override
    {
        dm.removeChangeListener (this);
    }

    void paint (juce::Graphics& g) override { g.fillAll (Theme::p().window); }

    void resized() override
    {
        viewport.setBounds (getLocalBounds());
        const int w = juce::jmax (500, viewport.getMaximumVisibleWidth());
        content.setSize (w, totalContentHeight());
        layoutContent();
    }

private:
    struct Content : public juce::Component
    {
        AudioSettingsPanel& owner;
        explicit Content (AudioSettingsPanel& o) : owner (o) {}
        void paint (juce::Graphics& g) override { owner.paintContent (g); }
        void resized() override { owner.layoutContent(); }
    };

    void changeListenerCallback (juce::ChangeBroadcaster*) override { rebuildFromDevice(); }

    void applySetup (juce::AudioDeviceManager::AudioDeviceSetup setup)
    {
        lastError = dm.setAudioDeviceSetup (setup, true);
        rebuildFromDevice();
    }

    void rebuildFromDevice()
    {
        const juce::ScopedValueSetter<bool> guard (rebuilding, true);

        // Driver selector buttons
        driverButtons.clear();
        const auto currentType = dm.getCurrentAudioDeviceType();
        for (auto* t : dm.getAvailableDeviceTypes())
        {
            const auto typeName = t->getTypeName();
            auto btn = std::make_unique<juce::TextButton> (shortDriverButtonLabel (typeName));
            makeLamp (*btn, "key");
            btn->setTooltip (driverButtonTooltip (typeName));
            btn->setToggleState (typeName == currentType, juce::dontSendNotification);
            btn->onClick = [this, typeName]
            {
                lastError.clear();
                const auto prevOut = dm.getAudioDeviceSetup().outputDeviceName;
                dm.setCurrentAudioDeviceType (typeName, false);
                juce::StringArray newOutputs;
                if (auto* dt = dm.getCurrentDeviceTypeObject())
                {
                    dt->scanForDevices();
                    newOutputs = dt->getDeviceNames (false);
                }
                auto s = dm.getAudioDeviceSetup();
                s.outputDeviceName = newOutputs.contains (prevOut) ? prevOut : juce::String();
                s.inputDeviceName.clear();
                s.bufferSize = 0;   // let the newly selected driver pick its native default/low-latency buffer
                lastError = dm.setAudioDeviceSetup (s, true);
                rebuildFromDevice();
            };
            content.addAndMakeVisible (*btn);
            driverButtons.push_back (std::move (btn));
        }

        auto* type = dm.getCurrentDeviceTypeObject();
        const auto setup = dm.getAudioDeviceSetup();
        hasSeparateInput = (type != nullptr && type->hasSeparateInputsAndOutputs());

        outputNames.clear();
        outputBox.clear (juce::dontSendNotification);
        outputBox.addItem ("<none>", 1);
        if (type != nullptr)
        {
            outputNames = type->getDeviceNames (false);
            for (int i = 0; i < outputNames.size(); ++i)
                outputBox.addItem (outputNames[i], i + 2);
        }
        const int outIdx = setup.outputDeviceName.isEmpty() ? -1 : outputNames.indexOf (setup.outputDeviceName);
        outputBox.setSelectedId (outIdx >= 0 ? outIdx + 2 : 1, juce::dontSendNotification);

        inputNames.clear();
        inputBox.clear (juce::dontSendNotification);
        inputBox.setVisible (hasSeparateInput);
        if (hasSeparateInput && type != nullptr)
        {
            inputBox.addItem ("<none> (recommended for strip mics)", 1);
            inputNames = type->getDeviceNames (true);
            for (int i = 0; i < inputNames.size(); ++i)
                inputBox.addItem (inputNames[i], i + 2);
            const int inIdx = setup.inputDeviceName.isEmpty() ? -1 : inputNames.indexOf (setup.inputDeviceName);
            inputBox.setSelectedId (inIdx >= 0 ? inIdx + 2 : 1, juce::dontSendNotification);
        }

        auto* dev = dm.getCurrentAudioDevice();
        sampleRates.clear();
        rateBox.clear (juce::dontSendNotification);
        bufferSizes.clear();
        bufferBox.clear (juce::dontSendNotification);
        outputChannelButtons.clear();
        inputChannelButtons.clear();

        if (dev != nullptr)
        {
            sampleRates = dev->getAvailableSampleRates();
            const double curSr = dev->getCurrentSampleRate();
            int srSel = 1;
            for (int i = 0; i < sampleRates.size(); ++i)
            {
                const double r = sampleRates[i];
                rateBox.addItem (juce::String (r / 1000.0, std::fmod (r, 1000.0) == 0.0 ? 0 : 1) + " kHz", i + 1);
                if (std::abs (r - curSr) < 1.0)
                    srSel = i + 1;
            }
            if (! sampleRates.isEmpty())
                rateBox.setSelectedId (srSel, juce::dontSendNotification);
            rateBox.setEnabled (! sampleRates.isEmpty());

            bufferSizes = dev->getAvailableBufferSizes();
            const int curBuf = dev->getCurrentBufferSizeSamples();
            int bufSel = 1;
            for (int i = 0; i < bufferSizes.size(); ++i)
            {
                const int b = bufferSizes[i];
                const double ms = curSr > 0.0 ? (1000.0 * b / curSr) : 0.0;
                bufferBox.addItem (juce::String (b) + " smp (" + juce::String (ms, 1) + " ms)", i + 1);
                if (b == curBuf)
                    bufSel = i + 1;
            }
            if (! bufferSizes.isEmpty())
                bufferBox.setSelectedId (bufSel, juce::dontSendNotification);
            bufferBox.setEnabled (! bufferSizes.isEmpty());

            const double sr = curSr > 0.0 ? curSr : 48000.0;
            const double inMs = 1000.0 * dev->getInputLatencyInSamples() / sr;
            const double outMs = 1000.0 * dev->getOutputLatencyInSamples() / sr;
            statusSummary = "Active: " + juce::String (dev->getCurrentBitDepth()) + "-bit  |  In "
                          + juce::String (inMs, 1) + " ms / Out " + juce::String (outMs, 1) + " ms";

            // Stereo pair channel keys (up to 16 outputs / 16 inputs)
            const auto outNames = dev->getOutputChannelNames();
            const auto activeOut = dev->getActiveOutputChannels();
            for (int ch = 0; ch < juce::jmin (16, outNames.size()); ch += 2)
            {
                const bool hasPair = (ch + 1) < outNames.size();
                const juce::String lbl = hasPair
                    ? ("Out " + juce::String (ch + 1) + "-" + juce::String (ch + 2) + ": " + outNames[ch])
                    : ("Out " + juce::String (ch + 1) + ": " + outNames[ch]);
                auto btn = std::make_unique<juce::TextButton> (lbl);
                makeLamp (*btn, "accent");
                btn->setClickingTogglesState (false);
                const bool on = activeOut[ch] || (hasPair && activeOut[ch + 1]);
                btn->setToggleState (on, juce::dontSendNotification);
                btn->onClick = [this, ch, hasPair, on]
                {
                    auto s = dm.getAudioDeviceSetup();
                    if (auto* d = dm.getCurrentAudioDevice())
                        if (s.useDefaultOutputChannels)
                            s.outputChannels = d->getActiveOutputChannels();
                    s.useDefaultOutputChannels = false;
                    s.outputChannels.setBit (ch, ! on);
                    if (hasPair)
                        s.outputChannels.setBit (ch + 1, ! on);
                    applySetup (s);
                };
                content.addAndMakeVisible (*btn);
                outputChannelButtons.push_back (std::move (btn));
            }

            const auto inNames = dev->getInputChannelNames();
            const auto activeIn = dev->getActiveInputChannels();
            for (int ch = 0; ch < juce::jmin (16, inNames.size()); ch += 2)
            {
                const bool hasPair = (ch + 1) < inNames.size();
                const juce::String lbl = hasPair
                    ? ("In " + juce::String (ch + 1) + "-" + juce::String (ch + 2) + ": " + inNames[ch])
                    : ("In " + juce::String (ch + 1) + ": " + inNames[ch]);
                auto btn = std::make_unique<juce::TextButton> (lbl);
                makeLamp (*btn, "accent");
                btn->setClickingTogglesState (false);
                const bool on = activeIn[ch] || (hasPair && activeIn[ch + 1]);
                btn->setToggleState (on, juce::dontSendNotification);
                btn->onClick = [this, ch, hasPair, on]
                {
                    auto s = dm.getAudioDeviceSetup();
                    if (auto* d = dm.getCurrentAudioDevice())
                        if (s.useDefaultInputChannels)
                            s.inputChannels = d->getActiveInputChannels();
                    s.useDefaultInputChannels = false;
                    s.inputChannels.setBit (ch, ! on);
                    if (hasPair)
                        s.inputChannels.setBit (ch + 1, ! on);
                    applySetup (s);
                };
                content.addAndMakeVisible (*btn);
                inputChannelButtons.push_back (std::move (btn));
            }

            testButton.setEnabled (true);
            controlPanelButton.setVisible (dev->hasControlPanel());
            controlPanelButton.setEnabled (dev->hasControlPanel());
        }
        else
        {
            rateBox.setEnabled (false);
            bufferBox.setEnabled (false);
            testButton.setEnabled (false);
            controlPanelButton.setVisible (false);
            statusSummary = "No audio device is currently active.";
        }

        if (getWidth() > 0 && getHeight() > 0)
            resized();
        content.repaint();
    }

    int totalContentHeight() const
    {
        int h = Theme::s3 * 2 + 52 + 10;   // outer pad + tip card
        if (lastError.isNotEmpty())
            h += 44 + 10;
        h += 78 + 10;                      // Driver card
        const int devRows = hasSeparateInput ? 5 : 4;
        h += (24 + 18 + devRows * 34 + 34) + 10;   // Device & format card
        if (! outputChannelButtons.empty() || ! inputChannelButtons.empty())
        {
            const int outRows = ((int) outputChannelButtons.size() + 1) / 2;
            const int inRows  = ((int) inputChannelButtons.size() + 1) / 2;
            h += 24 + 18
               + (outRows > 0 ? 18 + outRows * 30 : 0)
               + (inRows  > 0 ? 8 + 18 + inRows * 30 : 0);
        }
        return juce::jmax (440, h);
    }

    void paintContent (juce::Graphics& g)
    {
        const auto& t = Theme::p();
        g.fillAll (t.window);

        // Tip card
        g.setColour (t.selBg);
        g.fillRoundedRectangle (tipCard.toFloat(), Theme::panelRadius);
        g.setColour (t.line);
        g.drawRoundedRectangle (tipCard.toFloat().reduced (0.5f), Theme::panelRadius, 1.0f);
        g.setColour (t.accent);
        g.fillRect (tipCard.getX() + 1, tipCard.getY() + 6, 3, tipCard.getHeight() - 12);
        g.setFont (Theme::ui (12.5f));
        g.setColour (t.textDim);
        g.drawFittedText ("Use ASIO, WASAPI Low-Lat, or WASAPI Excl for sub-10 ms latency (standard WASAPI Shared "
                          "has a 10 ms Windows floor). Pick mics per strip under Input -> Windows input device.",
                          tipCard.reduced (14, 8), juce::Justification::centredLeft, 3);

        if (! errorCard.isEmpty())
        {
            g.setColour (t.selBg);
            g.fillRoundedRectangle (errorCard.toFloat(), Theme::panelRadius);
            g.setColour (t.mute);
            g.drawRoundedRectangle (errorCard.toFloat().reduced (0.5f), Theme::panelRadius, 1.0f);
            g.fillRect (errorCard.getX() + 1, errorCard.getY() + 6, 3, errorCard.getHeight() - 12);
            g.setFont (Theme::ui (12.5f));
            g.setColour (t.text);
            g.drawFittedText (lastError, errorCard.reduced (14, 6), juce::Justification::centredLeft, 2);
        }

        Theme::drawFaceplate (g, driverCard.toFloat());
        Theme::drawLegend (g, "Driver", driverLegend);

        Theme::drawFaceplate (g, deviceCard.toFloat());
        Theme::drawLegend (g, "Device and format", deviceLegend);
        g.setFont (Theme::ui (13.0f));
        g.setColour (t.textDim);
        g.drawText ("Output",      outputLabelArea, juce::Justification::centredLeft);
        if (hasSeparateInput)
            g.drawText ("Input",   inputLabelArea,  juce::Justification::centredLeft);
        g.drawText ("Sample rate", rateLabelArea,   juce::Justification::centredLeft);
        g.drawText ("Buffer size", bufferLabelArea, juce::Justification::centredLeft);

        g.setFont (Theme::mono (11.5f));
        g.setColour (t.textFaint);
        g.drawText (statusSummary, statusArea, juce::Justification::centredRight, true);

        if (! channelsCard.isEmpty())
        {
            Theme::drawFaceplate (g, channelsCard.toFloat());
            Theme::drawLegend (g, "Active channels", channelsLegend);
            g.setFont (Theme::ui (12.0f));
            g.setColour (t.textDim);
            if (! outChLabelArea.isEmpty())
                g.drawText ("Output channels", outChLabelArea, juce::Justification::centredLeft);
            if (! inChLabelArea.isEmpty())
                g.drawText ("Input channels",  inChLabelArea,  juce::Justification::centredLeft);
        }
    }

    void layoutContent()
    {
        auto r = content.getLocalBounds().reduced (Theme::s3);
        constexpr int pad = Theme::s3;

        tipCard = r.removeFromTop (52);
        r.removeFromTop (10);

        if (lastError.isNotEmpty())
        {
            errorCard = r.removeFromTop (44);
            r.removeFromTop (10);
        }
        else
        {
            errorCard = {};
        }

        driverCard = r.removeFromTop (78);
        {
            auto c = driverCard.reduced (pad);
            auto head = c.removeFromTop (22);
            rescanButton.setBounds (head.removeFromRight (84));
            driverLegend = head;
            c.removeFromTop (4);
            const int n = (int) driverButtons.size();
            if (n > 0)
            {
                const int bw = (c.getWidth() - (n - 1) * Theme::s1) / n;
                for (auto& b : driverButtons)
                {
                    b->setBounds (c.removeFromLeft (bw));
                    c.removeFromLeft (Theme::s1);
                }
            }
        }
        r.removeFromTop (10);

        const int devRows = hasSeparateInput ? 5 : 4;
        deviceCard = r.removeFromTop (24 + 18 + devRows * 34 + 34);
        {
            auto c = deviceCard.reduced (pad);
            deviceLegend = c.removeFromTop (18);
            c.removeFromTop (6);
            constexpr int labelW = 104;

            auto row = c.removeFromTop (28);
            outputLabelArea = row.removeFromLeft (labelW);
            outputBox.setBounds (row);
            c.removeFromTop (6);

            if (hasSeparateInput)
            {
                row = c.removeFromTop (28);
                inputLabelArea = row.removeFromLeft (labelW);
                inputBox.setBounds (row);
                c.removeFromTop (6);
            }
            else
            {
                inputLabelArea = {};
            }

            row = c.removeFromTop (28);
            rateLabelArea = row.removeFromLeft (labelW);
            rateBox.setBounds (row);
            c.removeFromTop (6);

            row = c.removeFromTop (28);
            bufferLabelArea = row.removeFromLeft (labelW);
            bufferBox.setBounds (row);
            c.removeFromTop (10);

            auto footer = c.removeFromTop (28);
            testButton.setBounds (footer.removeFromLeft (92));
            if (controlPanelButton.isVisible())
            {
                footer.removeFromLeft (Theme::s2);
                controlPanelButton.setBounds (footer.removeFromLeft (120));
            }
            footer.removeFromLeft (Theme::s2);
            statusArea = footer;
        }
        r.removeFromTop (10);

        if (! outputChannelButtons.empty() || ! inputChannelButtons.empty())
        {
            channelsCard = r;
            auto c = channelsCard.reduced (pad);
            channelsLegend = c.removeFromTop (18);
            c.removeFromTop (4);

            auto placeGrid = [] (juce::Rectangle<int>& area, std::vector<std::unique_ptr<juce::TextButton>>& btns)
            {
                const int rows = ((int) btns.size() + 1) / 2;
                const int colW = (area.getWidth() - Theme::s1) / 2;
                for (int idx = 0; idx < (int) btns.size(); ++idx)
                {
                    const int col = idx % 2, rowIdx = idx / 2;
                    btns[(size_t) idx]->setBounds (area.getX() + col * (colW + Theme::s1),
                                                   area.getY() + rowIdx * 30, colW, 26);
                }
                area.removeFromTop (rows * 30);
            };

            if (! outputChannelButtons.empty())
            {
                outChLabelArea = c.removeFromTop (18);
                placeGrid (c, outputChannelButtons);
            }
            else
            {
                outChLabelArea = {};
            }

            if (! inputChannelButtons.empty())
            {
                if (! outputChannelButtons.empty())
                    c.removeFromTop (8);
                inChLabelArea = c.removeFromTop (18);
                placeGrid (c, inputChannelButtons);
            }
            else
            {
                inChLabelArea = {};
            }
        }
        else
        {
            channelsCard = {};
            outChLabelArea = {};
            inChLabelArea = {};
        }
    }

    juce::AudioDeviceManager& dm;
    juce::Viewport viewport;
    Content content { *this };

    std::vector<std::unique_ptr<juce::TextButton>> driverButtons, outputChannelButtons, inputChannelButtons;
    juce::TextButton rescanButton { "Rescan" }, testButton { "Test tone" }, controlPanelButton { "Control panel..." };
    juce::ComboBox outputBox, inputBox, rateBox, bufferBox;
    juce::StringArray outputNames, inputNames;
    juce::Array<double> sampleRates;
    juce::Array<int> bufferSizes;
    juce::String lastError, statusSummary;
    bool hasSeparateInput = false, rebuilding = false;

    juce::Rectangle<int> tipCard, errorCard, driverCard, driverLegend, deviceCard, deviceLegend,
                         outputLabelArea, inputLabelArea, rateLabelArea, bufferLabelArea, statusArea,
                         channelsCard, channelsLegend, outChLabelArea, inChLabelArea;
};
}

void MainComponent::showAudioSettings()
{
    const auto display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
    const int maxH = display != nullptr ? juce::jmax (460, (int) display->userBounds.getHeight() - 60) : 640;
    auto* panel = new AudioSettingsPanel (engine);
    panel->setSize (580, juce::jmin (620, maxH));

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Audio settings";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::showSettings (SettingsPanel::Tab initialTab)
{
    if (auto* existing = settingsPanelRef.getComponent())
    {
        if (auto* sp = dynamic_cast<SettingsPanel*> (existing))
            sp->selectTab (initialTab);
        if (auto* dlg = existing->findParentComponentOfClass<juce::DialogWindow>())
            dlg->toFront (true);
        return;
    }

    SettingsPanel::Callbacks callbacks;
    callbacks.applyTheme = [this]
    {
        applyTheme();
        Session::save (engine);
    };
    callbacks.appearanceChanged = [this]
    {
        if (auto* w = window())
            w->setAlwaysOnTop (AppSettings::get().alwaysOnTop());
        applyLock();
        setSoundboardShown (AppSettings::get().soundboardShown());
        applyTheme();
        resized();
        updateStatus();
    };
    callbacks.remoteChanged = [this]
    {
        applyRemote();
        updateStatus();
    };
    callbacks.recordingChanged = [this]
    {
        applyReplaySettings();
        updateRecordButton();
    };
    callbacks.openAudioSettings  = [this] { showAudioSettings(); };
    callbacks.restartAudioEngine = [this] { restartAudioEngine (true); };
    callbacks.openHotkeys        = [this] { showHotkeys(); };
    callbacks.openRouting        = [this] { showRouting(); };
    callbacks.importSession      = [this] { loadSettings(); };
    callbacks.exportSession      = [this] { saveSettings(); };
    callbacks.importRigBundle    = [this] { importRigBundle(); };
    callbacks.exportRigBundle    = [this] { exportRigBundle(); };
    callbacks.resetSession       = [this] { resetSettings(); };
    callbacks.checkUpdatesNow    = [this] { updater.checkInBackground (true); };
    callbacks.openUpdater        = [this] { showUpdateDialog(); };
    callbacks.obsChanged         = [this] { applyObs(); updateStatus(); };
    callbacks.mediaKeysChanged   = [this] { applyMediaKeys(); };
    callbacks.getObsStatus       = [this] () -> std::tuple<juce::String, juce::String, bool, bool>
    {
        if (! obsClient.isEnabled())
            return { "OBS WebSocket disabled", "Default obs-websocket v5 port is 4455 (OBS -> Tools -> WebSocket Server Settings).", false, false };
        if (obsClient.isConnected())
        {
            const bool live = obsClient.isStreaming();
            const auto sc = obsClient.getCurrentScene();
            const juce::String title = live ? "Connected to OBS - STREAMING LIVE" : "Connected to OBS Studio";
            const juce::String detail = (sc.isNotEmpty() ? ("Program Scene: " + sc) : juce::String ("Ready"))
                                      + (AppSettings::get().obsAutoDmca() ? "  |  Auto-DMCA armed" : "");
            return { title, detail, true, live };
        }
        return { "Connecting to OBS WebSocket...",
                 obsClient.getLastError().isNotEmpty() ? obsClient.getLastError() : juce::String ("Retrying every 3 seconds..."),
                 false, false };
    };

    auto* panel = new SettingsPanel (engine, std::move (callbacks),
                                     latestUpdate.isValid(), latestUpdate.version, initialTab);
    settingsPanelRef = panel;

    const auto inside = getScreenBounds().reduced (24, 36);
    panel->setSize (juce::jmin (SettingsPanel::preferredWidth, juce::jmax (700, inside.getWidth())),
                    juce::jmin (SettingsPanel::preferredHeight, juce::jmax (460, inside.getHeight() - 28)));

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Settings";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::showPhoneRemote (juce::Component* anchor)
{
    const int port = remoteServer.isRunning() ? remoteServer.getPort() : AppSettings::get().wsPort();
    const auto urls = RemoteServer::getReachableUrls (port);
    auto panel = std::make_unique<PhoneRemotePanel> (
        urls, remoteServer.isRunning(), port,
        [this] { showSettings (SettingsPanel::Tab::Remote); });

    const auto targetBounds = anchor != nullptr
        ? getLocalArea (anchor, anchor->getLocalBounds().withLeft (juce::jmax (0, anchor->getWidth() - 180)))
        : getLocalBounds().withSizeKeepingCentre (10, 10);
    juce::CallOutBox::launchAsynchronously (std::move (panel), targetBounds, this);
}

void MainComponent::showUpdateDialog()
{
    if (! latestUpdate.isValid())
    {
        updater.checkInBackground (true);
        return;
    }

    if (updateWindow != nullptr)
    {
        updateWindow->toFront (true);
        return;
    }

    auto* panel = new UpdatePanel (latestUpdate, [this]
    {
        if (updateWindow != nullptr)
            updateWindow->exitModalState (0);
    });

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Update OpenMix";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    updateWindow = o.launchAsync();
    if (updateWindow != nullptr)
        updateWindow->setResizeLimits (460, 360, 1100, 860);
}

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source == &engine.getDeviceManager())
    {
        // The WAV headers carry the old rate: carrying on would play back at the wrong speed.
        auto& rec = engine.getRecorder();
        if (rec.isRecording() && std::abs (rec.getSampleRate() - engine.getSampleRate()) > 0.5)
        {
            toggleRecording();
            showNote ("Recording stopped: the sample rate changed. Saved to " + rec.getLastFolder().getFullPathName());
        }

        for (auto& s : console->strips) s->refreshDevice();
        for (auto& b : console->buses)  b->refreshDevice();
    }
    updateStatus();
}

void MainComponent::updateStatus()
{
    statusSegments.clearQuick();
    auto& dm = engine.getDeviceManager();
    StatusDisplay::State audioState;

    if (auto* device = dm.getCurrentAudioDevice())
    {
        const double sr = device->getCurrentSampleRate();
        const int bs = device->getCurrentBufferSizeSamples();
        const int reportedLatSamples = device->getInputLatencyInSamples() + device->getOutputLatencyInSamples();
        const double latencyMs = sr > 0.0 ? 1000.0 * (reportedLatSamples > 0 ? reportedLatSamples : bs) / sr : 0.0;
        const int devDropouts = juce::jmax (0, device->getXRunCount());
        const int linkDropouts = engine.getLinkDropouts();
        const int dropouts = devDropouts + linkDropouts;

        audioState.active      = true;
        audioState.driverBadge = compactDriverName (device->getTypeName());
        audioState.deviceName  = device->getName();
        audioState.rateAndBuf  = juce::String (sr / 1000.0, std::fmod (sr, 1000.0) == 0.0 ? 0 : 1) + " kHz / " + juce::String (bs);
        audioState.latency     = juce::String (latencyMs, 1) + " ms";
        audioState.dropouts    = AppSettings::get().showDropoutBadge() ? dropouts : 0;

        statusSegments.add (device->getTypeName() + " " + device->getName());
        statusSegments.add (audioState.rateAndBuf);
        statusSegments.add (audioState.latency);
        if (dropouts > 0)
        {
            const auto bridgeInfo = engine.getDropoutBreakdown();
            if (dropouts != lastLoggedDropouts)   // a timestamped trail for diagnosing link dropouts
                juce::Logger::writeToLog (juce::Time::getCurrentTime().toString (false, true, true, true) + " dropouts "
                                          + juce::String (dropouts) + " (device: " + juce::String (devDropouts)
                                          + ", links: " + engine.getDropoutBreakdown (true) + ")");
            lastLoggedDropouts = dropouts;
            // Crackles: say what usually fixes it, at most once a minute.
            if (dropouts > toastedDropouts && juce::Time::getMillisecondCounter() - lastDropoutToastMs > 60000)
            {
                toastedDropouts = dropouts;
                lastDropoutToastMs = juce::Time::getMillisecondCounter();
                toast.show ("Audio dropouts (crackles). A bigger buffer in Audio settings usually stops them.",
                            [this] { showAudioSettings(); }, { getWidth() / 2, statusBar.getY() - 10 }, "Audio settings");
            }
            statusSegments.add (juce::String (dropouts) + (dropouts == 1 ? " xrun" : " xruns")
                                + " (device: " + juce::String (devDropouts)
                                + (bridgeInfo.isNotEmpty() ? ", links: " + bridgeInfo : juce::String()) + ")");
        }
        else
        {
            statusSegments.add ("0 xruns");
        }
    }
    else
    {
        audioState.active = false;
        statusSegments.add ("No audio device. Click to open Audio settings.");
    }

    const bool split = engine.mainDeviceHasSplitClocks();
    if (split != showBanner)
    {
        showBanner = split;
        fixButton.setVisible (split);
        resized();
    }

    statusDisplay.setAudioState (audioState);
    statusDisplay.setTitle ("Audio settings. " + statusSegments.joinIntoString (", "));
    statusDisplay.setTooltip ("Click to configure audio driver, device, sample rate and buffer.\n"
                              + statusSegments.joinIntoString (juce::String::fromUTF8 ("  \xc2\xb7  ")));
    repaint (bannerArea);

    auto& settings = AppSettings::get();
    StatusBar::Telemetry tel;
    tel.live = audioState.active;
    tel.locked = settings.lockControls();
    tel.cpuPercent = audioState.active ? juce::roundToInt (engine.getCpuUsagePercent()) : 0;

    if (engine.getRecorder().isRecording())
    {
        const int elapsed = (int) engine.getRecorder().getElapsedSeconds();
        tel.recBadge = "REC " + juce::String (elapsed / 60).paddedLeft ('0', 2) + ":"
                     + juce::String (elapsed % 60).paddedLeft ('0', 2);
    }

    auto& scanner = engine.getScanner();
    if (scanner.isScanning() && scanner.getNumToScan() > 0)
        tel.scanBadge = "Scan " + juce::String (scanner.getNumDone()) + "/" + juce::String (scanner.getNumToScan());

    {
        // Strip inputs and bus outputs on a device that dropped out (unplugged, moved to another
        // port, stalled). maintainSources() reconnects them; until then this stays red.
        juce::StringArray lost;
        for (int i = 0; i < kNumStrips; ++i)
        {
            auto& s = engine.getStrip (i);
            if (s.active.load() && (SourceType) s.sourceType.load() == SourceType::Device
                && s.sourceDeviceName.isNotEmpty() && s.getExternalSource() == nullptr)
                lost.addIfNotAlreadyThere (s.sourceDeviceName);
        }
        for (int i = 0; i < kNumBuses; ++i)
        {
            auto& b = engine.getBus (i);
            if ((BusTarget) b.target.load() == BusTarget::Device && b.deviceName.isNotEmpty() && b.sink == nullptr)
                lost.addIfNotAlreadyThere (b.deviceName);
        }
        const auto setup = engine.getDeviceManager().getAudioDeviceSetup();
        if (dm.getCurrentAudioDevice() == nullptr && (setup.outputDeviceName.isNotEmpty() || setup.inputDeviceName.isNotEmpty()))
            lost.insert (0, setup.inputDeviceName.isNotEmpty() ? setup.inputDeviceName : setup.outputDeviceName);

        for (const auto& name : lost)
            if (! lostDevices.contains (name))
            {
                note = name + " disconnected. It reconnects by itself when it's back; click the red badge to restart the engine.";
                noteUntilMs = juce::Time::getMillisecondCounter() + 8000;
                break;
            }
        lostDevices = lost;

        if (lost.size() == 1)
            tel.deviceBadge = "Disconnected: " + lost[0];
        else if (lost.size() > 1)
            tel.deviceBadge = juce::String (lost.size()) + " devices disconnected";
    }

    if (note.isNotEmpty() && juce::Time::getMillisecondCounter() < noteUntilMs)
        tel.noteText = note;

    statusBar.setTelemetry (tel);

    std::vector<StatusBar::Service> services;
    if (settings.wsEnabled())
    {
        services.push_back ({
            "Phone", "Web",
            remoteServer.isRunning() ? ":" + juce::String (remoteServer.getPort()) : juce::String ("Port busy"),
            remoteServer.isRunning() ? StatusBar::ServiceState::Running : StatusBar::ServiceState::Error
        });
    }
    if (settings.obsEnabled())
    {
        services.push_back ({
            "OBS", "OBS",
            obsClient.isConnected() ? (obsClient.isStreaming() ? juce::String ("LIVE") : juce::String ("Ready"))
                                    : juce::String ("Offline"),
            obsClient.isConnected() ? StatusBar::ServiceState::Running : StatusBar::ServiceState::Standby
        });
    }
    statusBar.setServices (std::move (services));

    // Keep the audio capsule width matched to its exact content so there's never an awkward gap or collision.
    if (! statusBar.getBounds().isEmpty())
    {
        auto bar = statusBar.getBounds();
        const int maxRight = juce::jmin (580, bar.getWidth() * 50 / 100);
        const int pillW = statusDisplay.idealWidth (maxRight);
        const bool showAudioPill = bar.getWidth() > 380;
        statusDisplay.setVisible (showAudioPill);
        if (showAudioPill)
        {
            const auto target = bar.withLeft (bar.getRight() - consolePad() - pillW)
                                   .withRight (bar.getRight() - consolePad())
                                   .withSizeKeepingCentre (pillW, 26);
            if (statusDisplay.getBounds() != target)
                statusDisplay.setBounds (target);
            statusBar.setReservedRight (pillW + 16);
        }
        else
        {
            statusBar.setReservedRight (0);
        }
    }
}

namespace
{
inline void hashCombine (uint64_t& h, uint64_t v) noexcept
{
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
}

inline void hashFloat (uint64_t& h, float f) noexcept
{
    uint32_t bits = 0;
    std::memcpy (&bits, &f, sizeof (bits));
    hashCombine (h, bits);
}

inline void hashString (uint64_t& h, const juce::String& s) noexcept
{
    for (auto p = s.getCharPointer(); ! p.isEmpty(); ++p)
        hashCombine (h, (uint64_t) p.getAndAdvance());
    hashCombine (h, 0xff);
}

uint64_t fastMixHash (const MixerEngine& engine) noexcept
{
    uint64_t h = 14695981039346656037ULL;
    hashCombine (h, (uint64_t) engine.soloPreFader.load());
    hashCombine (h, (uint64_t) engine.talkbackStrip.load());
    hashCombine (h, (uint64_t) engine.monitorAltPair.load());
    hashFloat (h, engine.monitorDimDb.load());
    for (int g = 1; g <= ChannelStrip::numLinkGroups; ++g)
    {
        hashFloat (h, engine.groupFaderDb[(size_t) g].load());
        hashCombine (h, (uint64_t) engine.groupMute[(size_t) g].load());
        hashFloat (h, engine.busGroupFaderDb[(size_t) g].load());
        hashCombine (h, (uint64_t) engine.busGroupMute[(size_t) g].load());
    }
    hashCombine (h, (uint64_t) engine.monitorDim.load());
    hashCombine (h, (uint64_t) engine.monitorMono.load());
    hashCombine (h, (uint64_t) engine.monitorAlt.load());

    auto& nonConstEngine = const_cast<MixerEngine&> (engine);
    auto hashEq = [&] (const ProcessingParams& fx)
    {
        hashCombine (h, (uint64_t) fx.eqOn.load());
        hashCombine (h, (uint64_t) fx.eqCharacter.load());
        hashFloat   (h, fx.eqOutputGainDb.load());
        hashCombine (h, (uint64_t) fx.eqAutoGain.load());
        for (int k = 0; k < omx::kEqBands; ++k)
        {
            const size_t sk = (size_t) k;
            hashFloat   (h, fx.eqDb[sk].load());
            hashFloat   (h, fx.eqHz[sk].load());
            hashFloat   (h, fx.eqQ[sk].load());
            hashCombine (h, (uint64_t) fx.eqUsed[sk].load());
            hashCombine (h, (uint64_t) fx.eqBandOn[sk].load());
            hashCombine (h, (uint64_t) fx.eqShape[sk].load());
            hashCombine (h, (uint64_t) fx.eqSlope[sk].load());
            hashCombine (h, (uint64_t) fx.eqPlacement[sk].load());
            hashFloat   (h, fx.eqDynRangeDb[sk].load());
            hashFloat   (h, fx.eqDynThresholdDb[sk].load());
            hashCombine (h, (uint64_t) fx.eqDynAuto[sk].load());
        }
    };
    auto hashComp = [&] (const ProcessingParams& fx)
    {
        hashCombine (h, (uint64_t) fx.compOn.load());
        hashFloat   (h, fx.compThresholdDb.load());
        hashFloat   (h, fx.compRatio.load());
        hashFloat   (h, fx.compKneeDb.load());
        hashFloat   (h, fx.compAttackMs.load());
        hashFloat   (h, fx.compReleaseMs.load());
        hashCombine (h, (uint64_t) fx.compStyle.load());
        hashCombine (h, (uint64_t) fx.compAutoMakeup.load());
        hashFloat   (h, fx.compMakeupDb.load());
        hashFloat   (h, fx.compMix.load());
        hashFloat   (h, fx.compScHpfHz.load());
        hashFloat   (h, fx.compLookaheadMs.load());
    };
    for (int s = 0; s < kNumStrips; ++s)
    {
        const auto& st = nonConstEngine.getStrip (s);
        hashCombine (h, (uint64_t) st.active.load());
        if (! st.active.load())
            continue;
        hashFloat (h, st.gainDb.load());
        hashFloat (h, st.faderDb.load());
        hashCombine (h, (uint64_t) st.mute.load());
        hashCombine (h, (uint64_t) st.solo.load());
        hashCombine (h, (uint64_t) st.soloSafe.load());
        hashCombine (h, (uint64_t) st.mono.load());
        hashCombine (h, (uint64_t) st.invertPolarity.load());
        hashCombine (h, (uint64_t) st.automix.load());
        hashCombine (h, (uint64_t) st.linkGroup.load());
        hashFloat (h, st.syncDelayMs.load());
        hashString (h, st.name);
        hashCombine (h, (uint64_t) st.colour);
        hashCombine (h, (uint64_t) st.icon);
        hashCombine (h, (uint64_t) (uint32_t) st.viewMask);
        for (int b = 0; b < kNumBuses; ++b)
        {
            hashCombine (h, (uint64_t) st.busOn[b].load());
            hashFloat (h, st.sendDb[b].load());
            hashCombine (h, (uint64_t) st.sendPre[b].load());
        }
        hashFloat (h, st.pad.x.load());
        hashFloat (h, st.pad.y.load());
        hashCombine (h, (uint64_t) st.pad.mode.load());
        hashCombine (h, (uint64_t) st.fx.denoiseOn.load());
        hashFloat (h, st.fx.denoiseAmount.load());
        hashCombine (h, (uint64_t) st.fx.denoiseModel.load());
        hashCombine (h, (uint64_t) st.fx.gateOn.load());
        hashFloat (h, st.fx.gateThresholdDb.load());
        hashFloat (h, st.fx.gateRangeDb.load());
        hashFloat (h, st.fx.gateAttackMs.load());
        hashFloat (h, st.fx.gateHoldMs.load());
        hashFloat (h, st.fx.gateReleaseMs.load());
        hashFloat (h, st.fx.gateHysteresisDb.load());
        hashFloat (h, st.fx.gateScHpfHz.load());
        hashFloat (h, st.fx.gateLookaheadMs.load());
        hashCombine (h, (uint64_t) st.fx.hpfOn.load());
        hashFloat (h, st.fx.hpfHz.load());
        hashCombine (h, (uint64_t) st.fx.lpfOn.load());
        hashFloat (h, st.fx.lpfHz.load());
        hashEq (st.fx);
        hashComp (st.fx);
        hashCombine (h, (uint64_t) st.fx.deessOn.load());
        hashFloat (h, st.fx.deessThresholdDb.load());
        hashFloat (h, st.fx.deessMaxDb.load());
        hashFloat (h, st.fx.deessFreqHz.load());
        hashCombine (h, (uint64_t) st.fx.deessWideband.load());
        hashCombine (h, (uint64_t) st.fx.breathOn.load());
        hashFloat (h, st.fx.breathDb.load());
        hashCombine (h, (uint64_t) st.fx.plosiveOn.load());
        hashCombine (h, (uint64_t) st.fx.clickOn.load());
        hashCombine (h, (uint64_t) st.fx.duckOn.load());
        hashCombine (h, (uint64_t) st.fx.duckSource.load());
        hashFloat (h, st.fx.duckDepthDb.load());
        hashFloat (h, st.fx.duckThresholdDb.load());
        hashFloat (h, st.fx.duckAttackMs.load());
        hashFloat (h, st.fx.duckHoldMs.load());
        hashFloat (h, st.fx.duckReleaseMs.load());
        hashCombine (h, (uint64_t) st.fx.reverbOn.load());
        hashFloat (h, st.fx.reverbRoom.load());
        hashFloat (h, st.fx.reverbDamp.load());
        hashFloat (h, st.fx.reverbPreDelayMs.load());
        hashFloat (h, st.fx.reverbWidth.load());
        hashFloat (h, st.fx.reverbMix.load());
        hashFloat (h, st.fx.reverbBrightness.load());
        hashFloat (h, st.fx.reverbHpfHz.load());
        hashCombine (h, (uint64_t) st.fx.limiterOn.load());
        hashFloat (h, st.fx.limiterDriveDb.load());
        hashFloat (h, st.fx.limiterCeilingDb.load());
        hashFloat (h, st.fx.limiterReleaseMs.load());
        hashCombine (h, (uint64_t) st.fx.limiterStyle.load());
    }

    for (int b = 0; b < kNumBuses; ++b)
    {
        const auto& bus = engine.getBus (b);
        hashCombine (h, (uint64_t) bus.active.load());
        if (! bus.active.load())
            continue;
        hashCombine (h, (uint64_t) bus.monitor.load());
        hashString (h, bus.customName);
        hashCombine (h, (uint64_t) bus.colour);
        hashCombine (h, (uint64_t) bus.icon);
        hashCombine (h, (uint64_t) (uint32_t) bus.viewMask);
        hashFloat (h, bus.faderDb.load());
        hashCombine (h, (uint64_t) bus.mute.load());
        hashCombine (h, (uint64_t) bus.normOn.load());
        hashFloat (h, bus.normTargetLufs.load());
        hashCombine (h, (uint64_t) bus.tpLimitOn.load());
        hashFloat (h, bus.tpCeilingDb.load());
        hashCombine (h, (uint64_t) engine.talkbackBus[(size_t) b].load());
        for (int d = 0; d < kNumBuses; ++d)
        {
            hashCombine (h, (uint64_t) bus.feedOn[(size_t) d].load());
            hashFloat (h, bus.feedDb[(size_t) d].load());
        }
        hashEq (bus.fx);
        hashComp (bus.fx);
        hashFloat (h, bus.pad.x.load());
        hashFloat (h, bus.pad.y.load());
        hashCombine (h, (uint64_t) bus.pad.mode.load());
        for (int m = 0; m < VoicePadParams::numModes; ++m)
        {
            hashFloat (h, bus.pad.modeX[(size_t) m].load());
            hashFloat (h, bus.pad.modeY[(size_t) m].load());
        }
    }
    return h;
}
} // namespace

void MainComponent::timerCallback()
{
    stepSceneGlide();
    DeskEvents::checkHover();
    for (auto& s : console->strips) if (s->isVisible()) s->tick();
    for (auto& b : console->buses)  if (b->isVisible()) b->tick();

    if (++ticks % 15 == 0)
    {
        updateStatus();
        updateRecordButton();
    }

    if (ticks % 30 == 0)
    {
        engine.sampleHealthTimeline();
        if (engine.getReplay().isMultiTrack())
        {
            const auto sig = computeReplayStemSignature();
            if (sig != lastReplayStemSignature)
                applyReplaySettings();
        }
        if (engine.getRecorder().isRecording())
        {
            juce::String maintMsg;
            bool stoppedRec = false;
            if (engine.getRecorder().checkMaintenance (maintMsg, stoppedRec))
            {
                updateRecordButton();
                updateStatus();
                if (stoppedRec)
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Recording stopped", maintMsg);
                else if (maintMsg.isNotEmpty())
                    showNote (maintMsg);
            }
        }
        checkAutoSceneSwitch();
    }

    // Changes made over OSC: refresh what's on screen.
    if (const int ext = engine.externalChanges.load(); ext != lastExternalChanges)
    {
        lastExternalChanges = ext;
        for (auto& s : console->strips) if (s->isVisible()) s->refreshFromStrip();
        for (auto& b : console->buses)  if (b->isVisible()) b->refreshFromBus();
        console->soundboard.refresh();
        if (mediaPanel != nullptr)
            mediaPanel->refresh();
        updateSceneButton();
        if (const bool show = engine.talkbackStrip.load() >= 0; show != talkButton.isVisible())
        {
            talkButton.setVisible (show);
            resized();
        }
        talkButton.setToggleState (engine.talkbackOn.load(), juce::dontSendNotification);
    }

    sidebarView.setShowMiniBar (engine.getMediaPlayer().getActiveTrack().has_value() || engine.getMediaPlayer().isPlaying());

    if (AppSettings::get().mediaKeysEnabled() && mediaKeys.isAttached())
    {
        const auto tr = engine.getMediaPlayer().getActiveTrack();
        const bool pl = engine.getMediaPlayer().isPlaying();
        const auto tid = tr ? tr->id : juce::String();
        if (tid != lastSmtcTrackId || pl != lastSmtcPlaying)
        {
            lastSmtcTrackId = tid;
            lastSmtcPlaying = pl;
            mediaKeys.updateMetadata (tr ? tr->title : juce::String(),
                                      tr ? tr->artist : juce::String(),
                                      tr ? tr->album : juce::String(),
                                      tr.has_value(), pl);
        }
    }

    // A mic or device input that gives digital silence for 10 s is unplugged, muted at the
    // device or blocked by Windows privacy. Quiet rooms still have a noise floor above this.
    if (! AppSettings::get().silenceAlertEnabled())
    {
        silentTicks.fill (0);
    }
    else
    {
        for (int s = 0; s < kNumStrips; ++s)
        {
            auto& strip = engine.getStrip (s);
            const int src = strip.sourceType.load();
            const float peak = strip.inputPeak.exchange (-1.0f);
            auto& silent = silentTicks[(size_t) s];
            const bool hardware = src == (int) SourceType::Main || src == (int) SourceType::Device;
            if (! strip.active.load() || strip.mute.load() || ! hardware || peak < 0.0f || peak > 1.0e-5f)
            {
                silent = 0;
                continue;
            }
            if (++silent == 300)
                showNote (engine.getStripName (s)
                          + " has had no signal for 10 seconds. Check the cable, the device's mute switch"
                            " or Windows microphone privacy.");
        }
    }

    // Undo history: a new step whenever the mix changed, but not mid-drag.
    if (ticks % 10 == 0 && sceneGlide.empty() && ! juce::ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown())
    {
        const uint64_t h = fastMixHash (engine);
        if (! hasMixHash || h != lastMixHash)
        {
            lastMixHash = h;
            hasMixHash = true;
            history.offer (captureMixText());
        }
    }

    // Push the new state to phone / WebSocket clients.
    remoteServer.broadcastStateIfChanged();

    // Re-check GitHub every ~30 minutes while running so new releases show up live.
    if (ticks % (30 * 60 * 30) == 0 && AppSettings::get().checkForUpdates())
        updater.checkInBackground (false);

    if (ticks % 60 == 0)
    {
        engine.maintainSources();

        if (const int mode = AppSettings::get().autoRestart(); mode > 0)
        {
            const auto setup = engine.getDeviceManager().getAudioDeviceSetup();
            auto* device = engine.getDeviceManager().getCurrentAudioDevice();
            const bool restart = (setup.outputDeviceName.isNotEmpty() || setup.inputDeviceName.isNotEmpty())
                              && (device == nullptr || ! device->isPlaying());
            if (restart)
            {
                restartAudioEngine (false);
            }
            else if (mode == 2 && ! deviceScanInFlight.exchange (true))
            {
                juce::Component::SafePointer<MainComponent> safe (this);
                std::thread ([safe]
                {
                    juce::String list;
                    if (auto type = std::unique_ptr<juce::AudioIODeviceType> (
                            juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::shared)))
                    {
                        type->scanForDevices();
                        list = type->getDeviceNames (true).joinIntoString ("|") + "#"
                             + type->getDeviceNames (false).joinIntoString ("|");
                    }
                    juce::MessageManager::callAsync ([safe, list]
                    {
                        if (safe == nullptr)
                            return;
                        safe->deviceScanInFlight.store (false);
                        if (list.isNotEmpty())
                        {
                            const bool changed = safe->lastDeviceList.isNotEmpty() && list != safe->lastDeviceList;
                            safe->lastDeviceList = list;
                            if (changed)
                                safe->restartAudioEngine (false);
                        }
                    });
                }).detach();
            }
        }
        for (auto& s : console->strips) s->refreshDevice();
        for (auto& b : console->buses)  b->refreshDevice();
    }

    if (ticks % 300 == 0)
        Session::save (engine, true);   // plugin state refreshed at most once a minute here
}

//==============================================================================

void MainComponent::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.window);

    // Header rail with subtle vertical surface gradient (mockup menu-bar style)
    const auto headerTop = t.dark ? juce::Colour (0xff303035) : juce::Colour (0xffe6e6e8);
    g.setGradientFill (juce::ColourGradient::vertical (headerTop, (float) headerArea.getY(), t.panel, (float) headerArea.getBottom()));
    g.fillRect (headerArea);
    g.setColour (t.line);
    g.fillRect (headerArea.withTop (headerArea.getBottom() - 1));

    // App icon + name + clean vertical divider before Mixer / View / Setup
    auto brand = headerArea.reduced (consolePad(), 0).removeFromLeft (114);
    static const auto icon = TrayIcon::makeIcon (48);
    g.drawImage (icon, brand.removeFromLeft (24).withSizeKeepingCentre (24, 24).toFloat(), juce::RectanglePlacement::centred);
    brand.removeFromLeft (Theme::s2);
    g.setColour (t.text);
    g.setFont (Theme::ui (15.5f, true));
    g.drawText ("OpenMix", brand, juce::Justification::centredLeft, false);

    g.setColour (t.line);
    g.fillRect (consolePad() + 114, headerArea.getCentreY() - 10, 1, 20);

    // Divider between the transport group (record, replay) and the window tools.
    if (transportDividerX > 0)
    {
        g.setColour (t.line);
        g.fillRect (transportDividerX, headerArea.getCentreY() - 12, 1, 24);
    }

    // Clock-drift warning (text first, the edge is secondary)
    if (showBanner)
    {
        const auto b = bannerArea.toFloat();
        g.setColour (t.panel);
        g.fillRoundedRectangle (b, Theme::panelRadius);
        g.setColour (t.meterMid);
        g.drawRoundedRectangle (b.reduced (0.75f), Theme::panelRadius, 1.5f);
        g.setColour (t.text);
        g.setFont (Theme::ui (13.0f));
        g.drawFittedText ("Your mic and your output are two different devices in Audio settings. Their clocks drift apart, "
                          "which causes crackling. Set Input to <none> there, then choose the mic with a strip's "
                          "\"Windows input device\".",
                          bannerArea.reduced (Theme::s4, 0).withTrimmedRight (fixButton.getWidth() + Theme::s4),
                          juce::Justification::centredLeft, 2);
    }
}

bool MainComponent::keyStateChanged (bool isKeyDown)
{
    if (! isKeyDown)
        console->soundboard.releaseKeys();   // Hold pads stop when their key is let go
    return false;
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    // Shortcuts while OpenMix is focused. If a global hotkey just fired for this key press,
    // it has already been handled: don't act twice.
    if (juce::Time::getMillisecondCounter() - hotkeys.getLastFireMs() < 250)
        return true;

    const auto mods = key.getModifiers();
    const int code = juce::CharacterFunctions::toUpperCase ((juce::juce_wchar) key.getKeyCode());
    if (key.getTextCharacter() == '?' && ! mods.isCtrlDown() && ! mods.isAltDown())
    {
        showShortcuts();
        return true;
    }
    if (mods.isCtrlDown() && ! mods.isAltDown() && (code == 'Z' || code == 'Y'))
    {
        undoMix (code == 'Y' || mods.isShiftDown());   // Ctrl+Y or Ctrl+Shift+Z redo
        return true;
    }
    if (mods.isCtrlDown() && ! mods.isShiftDown() && ! mods.isAltDown() && code == 'R')
    {
        restartAudioEngine (true);
        return true;
    }
    if (mods.isCtrlDown() && mods.isShiftDown() && (key.getKeyCode() == 'R' || key.getKeyCode() == 'r'))
    {
        toggleRecording();
        return true;
    }
    if (mods.isCtrlDown() && ! mods.isShiftDown() && ! mods.isAltDown() && code == 'B')
    {
        setSidebarShown (! sidebarView.isVisible());
        return true;
    }
    if (mods.isCtrlDown() && mods.isShiftDown() && ! mods.isAltDown() && code == 'F')
    {
        setDeskFolded (! Theme::isDeskFolded());
        return true;
    }
    if (mods.isCtrlDown() && mods.isShiftDown() && (key.getKeyCode() == 'S' || key.getKeyCode() == 's'))
    {
        saveReplay();
        return true;
    }
    if (mods.isCtrlDown() && ! mods.isShiftDown() && ! mods.isAltDown() && code == 'K')
    {
        if (commandPalette != nullptr)
            hideCommandPalette();
        else
            showCommandPalette();
        return true;
    }

    // Keyboard mixing: Left / Right pick a strip, Up / Down move its fader (Shift: 0.1 dB),
    // M mutes, S solos. Only keys no focused control used reach here.
    if (! mods.isCtrlDown() && ! mods.isAltDown())
    {
        if (key.isKeyCode (juce::KeyPress::leftKey) || key.isKeyCode (juce::KeyPress::rightKey))
            return stepStripSelection (key.isKeyCode (juce::KeyPress::rightKey) ? 1 : -1);
        if (key.isKeyCode (juce::KeyPress::upKey) || key.isKeyCode (juce::KeyPress::downKey))
        {
            const float step = (key.isKeyCode (juce::KeyPress::upKey) ? 1.0f : -1.0f) * (mods.isShiftDown() ? 0.1f : 1.0f);
            if (forSelectedStrips ([step] (ChannelStrip& st) { st.faderDb.store (juce::jlimit (-60.0f, 12.0f, st.faderDb.load() + step)); }))
                return true;
        }
        if (! mods.isShiftDown() && (code == 'M' || code == 'S'))
            if (forSelectedStrips ([code] (ChannelStrip& st) { auto& k = code == 'M' ? st.mute : st.solo; k.store (! k.load()); }))
                return true;
    }

    // 1-9 and 0 play the soundboard page's pads while it's shown (text fields keep their digits).
    if (console->soundboard.isShowing() && console->soundboard.pressKey (key))
        return true;

    // Tab arrives here from children too (unhandled keys bubble up). Only step in when the
    // window itself has focus, otherwise let JUCE's normal focus order work.
    if (key.isKeyCode (juce::KeyPress::tabKey) && hasKeyboardFocus (false))
    {
        if (auto traverser = createKeyboardFocusTraverser())
        {
            auto all = traverser->getAllComponents (this);
            if (! all.empty())
                (key.getModifiers().isShiftDown() ? all.back() : all.front())->grabKeyboardFocus();
        }
        return true;
    }
    return false;
}

//==============================================================================
// Creator tools

void MainComponent::setFloatingShown (FloatingMetersView::Kind kind, bool show)
{
    auto& slot = kind == FloatingMetersView::Kind::Mini ? miniWindow : metersWindow;
    if (! show)
    {
        if (slot != nullptr)
            slot->closeButtonPressed();
        return;
    }
    if (slot != nullptr)
    {
        slot->toFront (true);
        return;
    }
    slot = std::make_unique<FloatingMetersWindow> (kind, engine, [this] (int b) -> std::shared_ptr<BusAnalysis>
    {
        return juce::isPositiveAndBelow (b, kNumBuses) ? console->buses[(size_t) b]->getAnalysis() : nullptr;
    });
    juce::Component::SafePointer<MainComponent> safe (this);
    slot->onClosed = [safe, kind]
    {
        // Deleted after the close click has finished with the window.
        juce::MessageManager::callAsync ([safe, kind]
        {
            if (safe != nullptr)
                (kind == FloatingMetersView::Kind::Mini ? safe->miniWindow : safe->metersWindow).reset();
        });
    };
}

void MainComponent::setSpillGroup (int group)
{
    console->spillGroup = juce::jlimit (0, ChannelStrip::numLinkGroups, group);
    console->relayout();
    showNote (group > 0 ? "Showing group " + juce::String (group) + " only. Mixer > Spill a fader group > Every strip shows the rest."
                        : juce::String ("Showing every strip"));
}

void MainComponent::setDeskFolded (bool folded)
{
    Theme::setDeskFolded (folded);
    AppSettings::get().setDeskFolded (folded);
    foldButton.setToggleState (folded, juce::dontSendNotification);
    for (auto& s : console->strips) { s->resized(); s->repaint(); }
    for (auto& b : console->buses)  { b->resized(); b->repaint(); }
    resized();
    console->relayout();   // after the window layout, so the columns slide to their new widths
}

void MainComponent::showShortcuts()
{
    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Shortcuts and gestures",
                          juce::String ("Keys\n"
                          "  Ctrl+Z / Ctrl+Y: Undo / redo the mix\n"
                          "  Ctrl+R: Restart the audio engine\n"
                          "  Ctrl+Shift+R: Start / stop recording\n"
                          "  Ctrl+Shift+S: Save a replay\n"
                          "  Ctrl+Shift+F: Fold the desk\n"
                          "  Ctrl+K: Command Palette (quick jump)\n"
                          "  Ctrl+B: Show or hide the sidebar\n"
                          "  1-9, 0: Soundboard pads (when shown)\n"
                          "  ?: This list\n\n"
                          "On a fader or knob\n"
                          "  Double-click or Home: Back to 0 dB (faders stick at 0 dB as you pass it)\n"
                          "  Right-click: Type an exact value\n"
                          "  Arrows / Page Up/Down: 1 dB / 6 dB steps (Shift for 0.1 dB)\n\n"
                          "On the desk\n"
                          "  Drag a name plate: Move a strip or bus\n"
                          "  Drop a strip on a bus: Send it there (or stop sending)\n"
                          "  Hover a name plate: See where it goes / what feeds it\n"
                          "  Double-click a plate: Rename\n"
                          "  Click a section header: Collapse it (Alt+click: every strip)\n"
                          "  Right-click a header: Collapse or hide it here or everywhere\n"
                          "  Drag across M / S keys: Switch many strips at once"), "Close", this);
}

void MainComponent::showFirstRunHints (int step)
{
    // A few tips, one after another, the first time OpenMix opens (View > Show the tips again).
    StripView* first = nullptr;
    for (int s : engine.getStripDisplayOrder())
        if (s < kNumUserStrips && console->strips[(size_t) s]->isShowing())
        {
            first = console->strips[(size_t) s].get();
            break;
        }
    juce::Rectangle<int> target;
    juce::String text;
    if (step == 0 && first != nullptr)
    {
        target = getLocalArea (first, first->getLocalBounds().removeFromBottom (30));
        text = "Drag a name plate to move a strip, or drop it on a bus to send it there. Hover it to see where it goes.";
    }
    else if (step <= 1 && first != nullptr && ! Theme::isDeskFolded())
    {
        step = 1;
        target = getLocalArea (first, first->getLocalBounds().withHeight (first->getHeight() / 3).withTrimmedTop (first->getHeight() / 6));
        text = "Click a section header to collapse it. Right-click it to hide it, here or on every strip.";
    }
    else if (step <= 2)
    {
        step = 2;
        target = getLocalArea (&foldButton, foldButton.getLocalBounds());
        text = "Fold squeezes the desk down to faders and meters. Press ? any time for every shortcut.";
    }
    else
    {
        AppSettings::get().setFloatingValue ("hintsShown", "1");
        return;
    }

    juce::AttributedString s;
    s.append (text, Theme::ui (13.0f), Theme::p().text);
    s.setWordWrap (juce::AttributedString::byWord);
    hint.setColour (juce::BubbleComponent::backgroundColourId, Theme::p().panel);
    hint.setColour (juce::BubbleComponent::outlineColourId, Theme::p().accent);
    hint.toFront (false);
    hint.showAt (target, s, 7000, true, false);
    juce::Timer::callAfterDelay (7300, [safe = juce::Component::SafePointer<MainComponent> (this), step]
    {
        if (safe != nullptr)
            safe->showFirstRunHints (step + 1);
    });
}

void DeskToast::show (const juce::String& t, std::function<void()> undo, juce::Point<int> bottomCentre, const juce::String& actionLabel)
{
    text = t;
    undoFn = std::move (undo);
    undoButton.setButtonText (actionLabel);
    undoButton.setVisible (undoFn != nullptr);
    const int w = juce::jmin (520, textWidthPx (Theme::ui (13.0f), text) + 40 + (undoFn ? 80 : 0));
    setBounds (juce::Rectangle<int> (w, 36).withCentre (bottomCentre.translated (0, -18)));
    setVisible (true);
    toFront (false);
    startTimer (6000);
}

DeskToast::DeskToast()
{
    makeButtonVariant (undoButton, "primary");
    undoButton.onClick = [this]
    {
        auto fn = std::move (undoFn);
        timerCallback();
        if (fn)
            fn();
    };
    addAndMakeVisible (undoButton);
}

void DeskToast::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.setColour (t.raised);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 8.0f);
    g.setColour (t.accent.withAlpha (0.6f));
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 8.0f, 1.0f);
    g.setColour (t.text);
    g.setFont (Theme::ui (13.0f));
    auto r = getLocalBounds().reduced (14, 0);
    if (undoButton.isVisible())
        r.removeFromRight (78);
    g.drawText (text, r, juce::Justification::centredLeft, true);
}

void DeskToast::resized()
{
    undoButton.setBounds (getLocalBounds().removeFromRight (78).reduced (8, 6));
}

void ValueBubble::show (const juce::String& v, juce::Point<int> at)
{
    value = v;
    const int w = textWidthPx (Theme::mono (12.0f), value) + 16;
    setBounds (at.x + 14, at.y - 30, w, 22);
    setVisible (true);
    toFront (false);
    repaint();
}

void ValueBubble::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.setColour (t.text);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 5.0f);
    g.setColour (t.window);
    g.setFont (Theme::mono (12.0f));
    g.drawText (value, getLocalBounds(), juce::Justification::centred, false);
}

void MainComponent::showNote (const juce::String& text)
{
    note = text;
    noteUntilMs = juce::Time::getMillisecondCounter() + 8000;
    updateStatus();
}

void MainComponent::updateRecordButton()
{
    auto& rec = engine.getRecorder();
    const bool on = rec.isRecording();
    recordButton.setToggleState (on, juce::dontSendNotification);

    if (on)
    {
        const int secs = (int) rec.getElapsedSeconds();
        recordButton.setButtonText ("Rec " + juce::String (secs / 60).paddedLeft ('0', 2) + ":" + juce::String (secs % 60).paddedLeft ('0', 2));
        recordButton.setTitle ("Stop recording");
        recordButton.setTooltip ("Recording. Click (or Ctrl+Shift+R) to stop.");
    }
    else
    {
        static const char* what[] { "every bus", "every strip", "buses and strips" };
        static const char* fmts[] { "WAV", "FLAC", "MP3" };
        const int fmtIdx = juce::jlimit (0, 2, AppSettings::get().recordFormat());
        recordButton.setButtonText ("Record");
        recordButton.setTitle ("Start recording");
        recordButton.setTooltip (juce::String ("Record ") + what[juce::jlimit (0, 2, AppSettings::get().recordWhat())]
                                 + (AppSettings::get().recordMixdown() ? " + combined Mix" : "")
                                 + " to " + fmts[fmtIdx] + " files (Ctrl+Shift+R). Right-click or the dots for options.");
    }

    auto& replay = engine.getReplay();
    replayButton.setEnabled (replay.isEnabled());
    replayButton.setButtonText (replay.isEnabled() ? "Replay " + juce::String ((int) replay.getSeconds()) + " s" : "Replay off");
    replayButton.setTitle (replay.isEnabled() ? "Save the last " + juce::String ((int) replay.getSeconds()) + " seconds" : "Replay buffer is off");
    replayButton.setTooltip (replay.isEnabled()
        ? "Save the last " + juce::String ((int) replay.getSeconds()) + " seconds of " + engine.getBusName (replay.sourceBus.load()) + " (Ctrl+Shift+S)."
        : juce::String ("Turn on the replay buffer in the recording options (the dots next to Record)."));
}

void MainComponent::toggleRecording()
{
    auto& rec = engine.getRecorder();
    if (rec.isRecording())
    {
        rec.stop();
        showNote ("Recording saved to " + rec.getLastFolder().getFullPathName());
        juce::Logger::writeToLog ("Recording saved to " + rec.getLastFolder().getFullPathName());
    }
    else
    {
        startRecording();
    }
    updateRecordButton();
}

void MainComponent::startRecording()
{
    const int what = AppSettings::get().recordWhat();
    std::vector<Recorder::Target> targets;

    if (what == 0 || what == 2)
        for (int b : engine.getBusDisplayOrder())
            if (engine.getBus (b).active.load())
            {
                const auto custom = engine.getBus (b).customName;
                const auto label = juce::String ("Bus ") + kBusNames[b] + (custom.isNotEmpty() ? " " + custom : juce::String());
                targets.push_back ({ label, true, b });
            }

    if (what == 1 || what == 2)
        for (int s : engine.getStripDisplayOrder())
        {
            auto& strip = engine.getStrip (s);
            if (strip.active.load())
                targets.push_back ({ juce::String (s + 1) + " " + engine.getStripName (s), false, s });
        }

    if (AppSettings::get().recordMixdown())
        targets.push_back ({ "Mix", false, -1, true });

    juce::String error;
    if (! engine.getRecorder().start (targets, engine.getSampleRate(), error))
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't start recording", error);
    else if (error.isNotEmpty())
        showNote ("Recording, but: " + error);
}

void MainComponent::showRecordMenu()
{
    auto& settings = AppSettings::get();
    juce::PopupMenu menu;

    menu.addSectionHeader ("Record (one stem file each)");
    const char* choices[] { "Every bus", "Every strip", "Buses and strips" };
    for (int i = 0; i < 3; ++i)
        menu.addItem (choices[i], ! engine.getRecorder().isRecording(), settings.recordWhat() == i, [this, i]
        {
            AppSettings::get().setRecordWhat (i);
            updateRecordButton();
        });
    menu.addItem ("Also record combined Mix file", ! engine.getRecorder().isRecording(), settings.recordMixdown(), [this]
    {
        AppSettings::get().setRecordMixdown (! AppSettings::get().recordMixdown());
        updateRecordButton();
    });

    juce::PopupMenu fmtMenu;
    fmtMenu.addItem ("WAV (16/24-bit PCM or 32-bit float, auto-splits >3.8 GB)", ! engine.getRecorder().isRecording(),
                     settings.recordFormat() == 0, [this]
    {
        AppSettings::get().setRecordFormat (0);
        updateRecordButton();
    });
    fmtMenu.addItem ("FLAC (Lossless 16/24-bit, ~55% smaller files)", ! engine.getRecorder().isRecording(),
                     settings.recordFormat() == 1, [this]
    {
        AppSettings::get().setRecordFormat (1);
        updateRecordButton();
    });
    fmtMenu.addItem ("MP3 (320 kbps, compact)", ! engine.getRecorder().isRecording(),
                     settings.recordFormat() == 2, [this]
    {
        AppSettings::get().setRecordFormat (2);
        updateRecordButton();
    });
    menu.addSubMenu ("Recording format", fmtMenu);

    menu.addSectionHeader ("Replay buffer (save the last seconds on demand)");
    const int curReplaySec = settings.replaySeconds();
    const bool customReplaySec = curReplaySec > 0 && curReplaySec != 30 && curReplaySec != 60 && curReplaySec != 120;
    for (int secs : { 0, 30, 60, 120 })
        menu.addItem (secs == 0 ? juce::String ("Off") : "Keep the last " + juce::String (secs) + " seconds", true,
                      curReplaySec == secs, [this, secs]
        {
            AppSettings::get().setReplaySeconds (secs);
            applyReplaySettings();
        });
    menu.addItem (customReplaySec ? ("Custom (" + juce::String (curReplaySec) + " s)...") : juce::String ("Custom duration..."),
                  true, customReplaySec, [this]
    {
        const int cur = AppSettings::get().replaySeconds();
        juce::Component::SafePointer<MainComponent> safe (this);
        showCustomValuePopup (&recordMenuButton, recordMenuButton.getScreenBounds(),
                              "Replay buffer (seconds)", juce::String (cur > 0 ? cur : 60), "0 .. 600 s",
                              [safe] (const juce::String& txt)
                              {
                                  if (safe == nullptr) return;
                                  const int sec = txt.equalsIgnoreCase ("off") ? 0 : juce::jlimit (0, 600, txt.getIntValue());
                                  AppSettings::get().setReplaySeconds (sec);
                                  safe->applyReplaySettings();
                              },
                              [safe]
                              {
                                  if (safe == nullptr) return;
                                  AppSettings::get().setReplaySeconds (60);
                                  safe->applyReplaySettings();
                              });
    });

    juce::PopupMenu source;
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
            source.addItem (engine.getBusName (b), true, settings.replayBus() == b, [this, b]
            {
                AppSettings::get().setReplayBus (b);
                applyReplaySettings();
            });
    menu.addSubMenu ("Replay listens to", source);

    menu.addItem ("Multi-track replay stems (Mix + strips + buses)", true, settings.replayMultiTrack(), [this]
    {
        AppSettings::get().setReplayMultiTrack (! AppSettings::get().replayMultiTrack());
        applyReplaySettings();
    });

    menu.addSeparator();
    menu.addItem ("Open recordings folder", []
    {
        auto dir = Recorder::getRecordingsFolder();
        dir.createDirectory();
        dir.startAsProcess();
    });

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (recordMenuButton));
}

juce::String MainComponent::computeReplayStemSignature() const
{
    juce::String sig;
    auto& eng = const_cast<MixerEngine&> (engine);
    for (int s : eng.getStripDisplayOrder())
        if (eng.getStrip (s).active.load())
            sig << "S" << s << ":" << eng.getStripName (s) << "|";
    for (int b : eng.getBusDisplayOrder())
        if (eng.getBus (b).active.load())
            sig << "B" << b << ":" << eng.getBusName (b) << "|";
    return sig;
}

void MainComponent::applyReplaySettings()
{
    auto& replay = engine.getReplay();
    replay.sourceBus.store (juce::jlimit (0, kNumBuses - 1, AppSettings::get().replayBus()));
    std::vector<ReplayBuffer::StemTarget> stems;
    if (AppSettings::get().replayMultiTrack())
    {
        stems.push_back ({ "Mix", ReplayBuffer::StemTarget::Mix, 0 });
        for (int s : engine.getStripDisplayOrder())
            if (engine.getStrip (s).active.load())
                stems.push_back ({ engine.getStripName (s), ReplayBuffer::StemTarget::Strip, s });
        for (int b : engine.getBusDisplayOrder())
            if (engine.getBus (b).active.load())
                stems.push_back ({ engine.getBusName (b), ReplayBuffer::StemTarget::Bus, b });
        lastReplayStemSignature = computeReplayStemSignature();
    }
    else
    {
        lastReplayStemSignature.clear();
    }
    replay.configure (engine.getSampleRate(), AppSettings::get().replaySeconds(), std::move (stems));
    updateRecordButton();
}

void MainComponent::saveReplay()
{
    if (! engine.getReplay().isEnabled())
    {
        showNote ("The replay buffer is off. Turn it on in the recording options.");
        return;
    }

    juce::Component::SafePointer<MainComponent> safe (this);
    engine.getReplay().save ([safe] (juce::File file, juce::String error)
    {
        if (safe == nullptr)
            return;
        if (file == juce::File())
            safe->showNote ("Replay not saved: " + error);
        else if (file.isDirectory())
            safe->showNote ("Replay stems saved: " + file.getFileName());
        else
            safe->showNote ("Replay saved: " + file.getFileName());
    });
}

void MainComponent::setSoundboardShown (bool shown)
{
    AppSettings::get().setSoundboardShown (shown);
    sidebar.setShown ("soundboard", shown);
    if (shown && ! sidebarView.isVisible() && ! getBounds().isEmpty())
        setSidebarShown (true);   // turning the soundboard on shows where it is
    else if (! getBounds().isEmpty())
        resized();                // its height changed
}

void MainComponent::setGpuRendering (bool on)
{
    // The whole window is drawn with OpenGL: slides, meters and drags stay smooth on a big desk.
    if (on == (gl != nullptr))
        return;
    if (on)
    {
        gl = std::make_unique<juce::OpenGLContext>();
        gl->setComponentPaintingEnabled (true);
        gl->setContinuousRepainting (false);
        // On the window, not this component: call-out boxes (voice pad, EQ, sends) are children of
        // the window and would sit behind this component's GL surface, unseen but still modal.
        gl->attachTo (*getTopLevelComponent());
    }
    else
    {
        gl->detach();
        gl.reset();
    }
    AppSettings::get().setFloatingValue ("gpu", on ? "1" : "0");
    repaint();
}

void MainComponent::parentHierarchyChanged()
{
    // Added to the window after the constructor attached GPU rendering to this component: move it.
    if (gl != nullptr && gl->getTargetComponent() != getTopLevelComponent())
    {
        gl->detach();
        gl->attachTo (*getTopLevelComponent());
    }
    applyMediaKeys();
}

void MainComponent::moveScene (int from, int to)
{
    const int n = (int) engine.scenes.size();
    if (! juce::isPositiveAndBelow (from, n) || ! juce::isPositiveAndBelow (to, n) || from == to)
        return;
    auto moved = std::move (engine.scenes[(size_t) from]);
    engine.scenes.erase (engine.scenes.begin() + from);
    engine.scenes.insert (engine.scenes.begin() + to, std::move (moved));

    // Where each old index went, so the current scene and scene hotkeys stay with their scene.
    auto remap = [from, to] (int i)
    {
        if (i == from) return to;
        if (from < to && i > from && i <= to) return i - 1;
        if (from > to && i >= to && i < from) return i + 1;
        return i;
    };
    if (engine.currentScene >= 0)
        engine.currentScene = remap (engine.currentScene);
    auto bindings = hotkeys.getBindings();
    for (auto& b : bindings)
        if (b.action == GlobalHotkeys::Action::RecallScene)
            b.index = remap (b.index);
    hotkeys.setBindings (std::move (bindings));
    hotkeys.save();
    updateSceneButton();
    Session::save (engine);
}

void MainComponent::giveAppAStrip (const juce::String& exe)
{
    const int s = engine.addStrip();
    if (s < 0)
    {
        showNote ("Every strip is in use. Remove one, or pick the app on an existing strip.");
        return;
    }
    juce::String error;
    if (! engine.setStripSourceApp (s, exe, error))
    {
        engine.removeStrip (s);
        showNote ("Couldn't capture " + exe + ": " + error);
        return;
    }
    const bool remembered = Session::recallAppMemory (engine, s);
    if (! remembered)
        engine.getStrip (s).name = exe.upToLastOccurrenceOf (".", false, true);
    console->strips[(size_t) s]->refreshFromStrip();
    console->relayout();
    Session::save (engine);
    DeskEvents::showToast (exe.upToLastOccurrenceOf (".", false, true) + (remembered ? " is back on a strip, as you had it"
                                                                                     : " has a strip"),
                           [this, s] { engine.removeStrip (s); console->relayout(); Session::save (engine); });
}

bool MainComponent::forSelectedStrips (const std::function<void (ChannelStrip&)>& fn)
{
    bool any = false;
    for (auto& v : console->strips)
        if (v->isVisible() && v->isSelected() && ! engine.getStrip (v->getIndex()).locked.load())
        {
            fn (engine.getStrip (v->getIndex()));
            any = true;
        }
    if (any)
        engine.externalChanges.fetch_add (1);   // the desk shows it
    return any;
}

bool MainComponent::stepStripSelection (int direction)
{
    std::vector<StripView*> order;
    for (int s : engine.getStripDisplayOrder())
        if (auto* v = console->strips[(size_t) s].get(); v->isVisible())
            order.push_back (v);
    if (order.empty())
        return false;
    int at = -1;
    for (int i = 0; i < (int) order.size(); ++i)
        if (order[(size_t) i]->isSelected())
            at = i;   // the last selected one
    const int next = at < 0 ? (direction > 0 ? 0 : (int) order.size() - 1)
                            : juce::jlimit (0, (int) order.size() - 1, at + direction);
    auto* v = order[(size_t) next];
    v->selectOnly();
    // Keep it in view when the desk scrolls.
    const auto b = v->getBoundsInParent();
    auto view = consoleView.getViewArea();
    if (b.getX() < view.getX())             consoleView.setViewPosition (b.getX(), view.getY());
    else if (b.getRight() > view.getRight()) consoleView.setViewPosition (b.getRight() - view.getWidth(), view.getY());
    return true;
}

void MainComponent::setSidebarShown (bool shown, bool animate)
{
    AppSettings::get().setSidebarShown (shown);
    sidebarPinned = shown;   // asked for by hand: shown even on a narrow window
    const bool wasShown = sidebarView.isVisible();
    const auto consoleFrom = consoleView.getBounds();
    resized();
    if (! animate || wasShown == sidebarView.isVisible() || ! isShowing())
        return;

    // The sidebar slides in from the right edge (or the desk widens over where it was).
    auto& animator = juce::Desktop::getInstance().getAnimator();
    const auto consoleTo = consoleView.getBounds();
    consoleView.setBounds (consoleFrom);
    animator.animateComponent (&consoleView, consoleTo, 1.0f, 180, false, 1.0, 0.4);
    if (sidebarView.isVisible())
    {
        const auto to = sidebarView.getBounds();
        sidebarView.setBounds (to.translated (to.getWidth() / 2, 0));
        sidebarView.setAlpha (0.0f);
        animator.animateComponent (&sidebarView, to, 1.0f, 180, false, 1.0, 0.4);
    }
}

void MainComponent::applyRemote()
{
    auto& settings = AppSettings::get();

    if (! settings.wsEnabled())
    {
        remoteServer.stop();
    }
    else
    {
        juce::String error;
        if (! remoteServer.start (settings.wsPort(), error))
            showNote ("Phone / WebSocket remote is off: " + error);
    }
}

void MainComponent::applyObs()
{
    auto& s = AppSettings::get();
    obsClient.configure (s.obsEnabled(), s.obsHost(), s.obsPort(), s.obsPassword(),
                         s.obsAutoDmca(), s.obsSyncScenes());
}

void MainComponent::applyMediaKeys()
{
    const bool en = AppSettings::get().mediaKeysEnabled();
    hotkeys.setMediaKeysEnabled (en);
    void* native = (getPeer() != nullptr) ? getPeer()->getNativeHandle() : nullptr;
    mediaKeys.attach (native, en);
    if (en && mediaKeys.isAttached())
    {
        const auto tr = engine.getMediaPlayer().getActiveTrack();
        mediaKeys.updateMetadata (tr ? tr->title : juce::String(),
                                  tr ? tr->artist : juce::String(),
                                  tr ? tr->album : juce::String(),
                                  tr.has_value(), engine.getMediaPlayer().isPlaying());
    }
}

void MainComponent::handleMediaTransport (WindowsMediaKeys::Command cmd)
{
    if (! AppSettings::get().mediaKeysEnabled())
        return;
    const auto now = juce::Time::getMillisecondCounter();
    if (now - lastMediaKeyMs < 140)
        return;   // dedupe between SMTC ButtonPressed and raw VK_MEDIA_* hook on the same tap
    lastMediaKeyMs = now;

    auto& mp = engine.getMediaPlayer();
    switch (cmd)
    {
        case WindowsMediaKeys::Command::Play:
            if (! mp.isPlaying()) mp.play();
            else mp.pause();
            break;
        case WindowsMediaKeys::Command::Pause:
            if (mp.isPlaying()) mp.pause();
            else mp.play();
            break;
        case WindowsMediaKeys::Command::Stop:     mp.stop(); break;
        case WindowsMediaKeys::Command::Next:     mp.next (true); break;
        case WindowsMediaKeys::Command::Previous: mp.previous(); break;
    }
    engine.externalChanges.fetch_add (1);
}

void MainComponent::showCommandPalette()
{
    std::vector<CommandPaletteItem> items;

    // 1. Scenes
    for (int i = 0; i < (int) engine.scenes.size(); ++i)
    {
        const auto& sc = engine.scenes[(size_t) i];
        items.push_back ({ "Scene", "Recall: " + sc.name,
                           (engine.currentScene == i ? "Active" : ""),
                           [this, i] { recallScene (i); } });
    }

    // 2. Media Player Transport & Tracks
    items.push_back ({ "Media", engine.getMediaPlayer().isPlaying() ? "Pause Media Player" : "Play Media Player", "Space",
                       [this] { engine.getMediaPlayer().togglePlayPause(); engine.externalChanges.fetch_add (1); } });
    items.push_back ({ "Media", "Next Track", "", [this] { engine.getMediaPlayer().next (true); engine.externalChanges.fetch_add (1); } });
    items.push_back ({ "Media", "Previous Track", "", [this] { engine.getMediaPlayer().previous(); engine.externalChanges.fetch_add (1); } });
    items.push_back ({ "Media", engine.getMediaPlayer().dmcaSafe.load() ? "Turn DMCA Safe OFF" : "Turn DMCA Safe ON",
                       "Mute virtual B buses",
                       [this] { auto& mp = engine.getMediaPlayer(); mp.dmcaSafe.store (! mp.dmcaSafe.load()); engine.externalChanges.fetch_add (1); } });
    for (const auto& tr : engine.getMediaPlayer().getAllTracks())
    {
        items.push_back ({ "Track", tr.title,
                           tr.artist.isNotEmpty() ? tr.artist : (tr.isStreamUrl ? "Stream" : tr.file.getFileName()),
                           [this, id = tr.id] { engine.getMediaPlayer().playTrack (id); sidebarView.setActiveTab (1); setSidebarShown (true); } });
    }

    // 3. Soundboard Pads
    items.push_back ({ "Sound", "Stop All Sounds", "", [this] { engine.getSoundboard().stopAll(); } });
    for (int p = 0; p < Soundboard::numPads; ++p)
    {
        const auto info = engine.getSoundboard().getPadInfo (p);
        if (info.file.isEmpty()) continue;
        const char pg = (char) ('A' + p / Soundboard::padsPerPage);
        const int slot = (p % Soundboard::padsPerPage + 1) % 10;
        items.push_back ({ "Sound", "Trigger Pad: " + (info.name.isNotEmpty() ? info.name : juce::File (info.file).getFileNameWithoutExtension()),
                           juce::String::charToString (pg) + juce::String (slot),
                           [this, p] { engine.getSoundboard().trigger (p); } });
    }

    // 4. Active Strips & Buses
    for (int s : engine.getStripDisplayOrder())
    {
        if (! engine.getStrip (s).active.load()) continue;
        const auto name = engine.getStripName (s);
        items.push_back ({ "Strip", (engine.getStrip (s).mute.load() ? "Unmute " : "Mute ") + name, "",
                           [this, s] { auto& st = engine.getStrip (s); st.mute.store (! st.mute.load()); engine.externalChanges.fetch_add (1); } });
        items.push_back ({ "Strip", (engine.getStrip (s).solo.load() ? "Unsolo " : "Solo ") + name, "",
                           [this, s] { auto& st = engine.getStrip (s); st.solo.store (! st.solo.load()); engine.externalChanges.fetch_add (1); } });
    }
    for (int b : engine.getBusDisplayOrder())
    {
        if (! engine.getBus (b).active.load()) continue;
        const auto name = engine.getBusName (b);
        items.push_back ({ "Bus", (engine.getBus (b).mute.load() ? "Unmute " : "Mute ") + name, "",
                           [this, b] { auto& bs = engine.getBus (b); bs.mute.store (! bs.mute.load()); engine.externalChanges.fetch_add (1); } });
    }

    // 5. Console & App Actions
    items.push_back ({ "App", engine.getRecorder().isRecording() ? "Stop Recording" : "Start Recording", "Ctrl+Shift+R", [this] { toggleRecording(); } });
    items.push_back ({ "App", "Save Replay Buffer", "Ctrl+Shift+S", [this] { saveReplay(); } });
    items.push_back ({ "App", Theme::isDeskFolded() ? "Unfold Desk Strips" : "Fold Desk Strips", "Ctrl+Shift+F", [this] { setDeskFolded (! Theme::isDeskFolded()); } });
    items.push_back ({ "App", "Open Media Cinema Window", "", [this] { if (mediaPanel != nullptr) mediaPanel->openCinemaWindow(); } });
    items.push_back ({ "App", "Open Routing Matrix", "", [this] { showRouting(); } });
    items.push_back ({ "App", "Open Global Hotkeys", "", [this] { showHotkeys(); } });
    items.push_back ({ "App", "Open Settings", "", [this] { showSettings(); } });
    items.push_back ({ "App", "Toggle Dark / Light Theme", "", [this] { toggleTheme(); } });

    commandPalette = std::make_unique<CommandPalette> (std::move (items), [this] { hideCommandPalette(); });
    addAndMakeVisible (*commandPalette);
    commandPalette->setBounds (getLocalBounds());
    commandPalette->toFront (true);
    commandPalette->focusSearch();
}

void MainComponent::hideCommandPalette()
{
    if (commandPalette != nullptr)
    {
        removeChildComponent (commandPalette.get());
        commandPalette.reset();
        grabKeyboardFocus();
    }
}

//==============================================================================
// Scenes

juce::StringArray MainComponent::stripNames() const
{
    juce::StringArray names;
    for (int s = 0; s < kNumStrips; ++s)
        names.add (const_cast<MixerEngine&> (engine).getStripName (s));
    return names;
}

juce::StringArray MainComponent::sceneNames() const
{
    juce::StringArray names;
    for (const auto& s : engine.scenes)
        names.add (s.name);
    return names;
}

void MainComponent::updateSceneButton()
{
    const bool has = juce::isPositiveAndBelow (engine.currentScene, (int) engine.scenes.size());
    const auto text = has ? engine.scenes[(size_t) engine.currentScene].name
                          : engine.scenes.empty() ? juce::String ("Save a scene") : juce::String ("None");
    sceneButton.setContent ("SCENE", text, false);
    sceneButton.setTitle ("Scene: " + text + ". Opens the scene menu.");
}

void MainComponent::recallScene (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) engine.scenes.size()))
        return;

    // Scene fade: remember the levels now, apply the scene, then glide from the old levels to
    // the new ones in the timer. Everything else (mutes, routing, processing) switches at once.
    const int ownFade = engine.scenes[(size_t) index].fadeMs;
    const int fadeMs = ownFade >= 0 ? ownFade : AppSettings::get().sceneFadeMs();
    std::vector<Glide> glide;
    if (fadeMs > 0)
    {
        for (int s = 0; s < kNumStrips; ++s)
        {
            auto& strip = engine.getStrip (s);
            glide.push_back ({ &strip.faderDb, strip.faderDb.load(), 0.0f });
            for (int b = 0; b < kNumBuses; ++b)
                glide.push_back ({ &strip.sendDb[b], strip.sendDb[b].load(), 0.0f });
        }
        for (int b = 0; b < kNumBuses; ++b)
            glide.push_back ({ &engine.getBus (b).faderDb, engine.getBus (b).faderDb.load(), 0.0f });
    }

    Session::applyScene (*engine.scenes[(size_t) index].state, engine, engine.scenes[(size_t) index].recall);

    sceneGlide.clear();
    for (auto g : glide)
    {
        g.to = g.value->load();
        if (g.to == g.from)
            continue;
        g.value->store (g.from);
        sceneGlide.push_back (g);
    }
    sceneGlideStart = juce::Time::getMillisecondCounter();
    sceneGlideMs = (juce::uint32) fadeMs;
    engine.currentScene = index;
    updateSceneButton();
    if (AppSettings::get().obsSyncScenes())
        obsClient.sendSwitchScene (engine.scenes[(size_t) index].name);
    showNote ("Scene: " + engine.scenes[(size_t) index].name);
}

void MainComponent::stepSceneGlide()
{
    if (sceneGlide.empty())
        return;
    const float t = juce::jlimit (0.0f, 1.0f, (float) (juce::Time::getMillisecondCounter() - sceneGlideStart) / (float) juce::jmax (1u, sceneGlideMs));
    for (const auto& g : sceneGlide)
        g.value->store (g.from + (g.to - g.from) * t);   // dB, like a moving fader
    if (t >= 1.0f)
        sceneGlide.clear();
    engine.externalChanges.fetch_add (1);   // the faders on screen follow
}

void MainComponent::saveScene (int index)
{
    if (juce::isPositiveAndBelow (index, (int) engine.scenes.size()))
    {
        engine.scenes[(size_t) index].state = Session::captureScene (engine);
        engine.currentScene = index;
        updateSceneButton();
        showNote ("Scene \"" + engine.scenes[(size_t) index].name + "\" updated");
        Session::save (engine);
        return;
    }

    auto* w = new juce::AlertWindow ("Save the current mix as a scene",
                                     "Levels, mutes, sends, processing and plugin bypass are saved. "
                                     "Sources, devices and plugins stay as they are when you switch.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", "Scene " + juce::String ((int) engine.scenes.size() + 1), "Name");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<MainComponent> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        const auto name = w->getTextEditorContents ("name").trim();
        auto& engine = safe->engine;
        engine.scenes.push_back ({ name.isNotEmpty() ? name : "Scene " + juce::String ((int) engine.scenes.size() + 1),
                                   Session::captureScene (engine) });
        engine.currentScene = (int) engine.scenes.size() - 1;
        safe->updateSceneButton();
        Session::save (engine);
    }), true);
}

void MainComponent::renameScene (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) engine.scenes.size()))
        return;

    auto* w = new juce::AlertWindow ("Rename scene", {}, juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", engine.scenes[(size_t) index].name, "Name");
    w->addButton ("Rename", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<MainComponent> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, index] (int result)
    {
        if (safe == nullptr || result != 1 || ! juce::isPositiveAndBelow (index, (int) safe->engine.scenes.size()))
            return;
        const auto name = w->getTextEditorContents ("name").trim();
        if (name.isNotEmpty())
            safe->engine.scenes[(size_t) index].name = name;
        safe->updateSceneButton();
        Session::save (safe->engine);
    }), true);
}

void MainComponent::deleteScene (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) engine.scenes.size()))
        return;

    const auto name = engine.scenes[(size_t) index].name;
    juce::Component::SafePointer<MainComponent> safe (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::QuestionIcon).withTitle ("Delete scene \"" + name + "\"?")
            .withMessage ("The mix as it is now doesn't change. Hotkeys and MIDI buttons for later scenes move up with them.")
            .withButton ("Delete", 1).withButton ("Cancel", 0).withAssociatedComponent (this),
        [safe, index] (int result)
        {
            if (safe == nullptr || result != 1 || ! juce::isPositiveAndBelow (index, (int) safe->engine.scenes.size()))
                return;
            auto& engine = safe->engine;
            engine.scenes.erase (engine.scenes.begin() + index);
            if (engine.currentScene == index)     engine.currentScene = -1;
            else if (engine.currentScene > index) --engine.currentScene;

            // Hotkeys that recall scenes keep pointing at the same scenes.
            auto bindings = safe->hotkeys.getBindings();
            std::vector<GlobalHotkeys::Binding> kept;
            for (auto b : bindings)
            {
                if (b.action == GlobalHotkeys::Action::RecallScene)
                {
                    if (b.index == index) continue;
                    if (b.index > index)  --b.index;
                }
                kept.push_back (b);
            }
            safe->hotkeys.setBindings (std::move (kept));
            safe->hotkeys.save();

            safe->updateSceneButton();
            Session::save (engine);
        });
}

void MainComponent::showSceneMenu()
{
    juce::PopupMenu menu;
    const int n = (int) engine.scenes.size();

    if (n == 0)
        menu.addItem ("No scenes yet. Save the current mix to make one.", false, false, nullptr);
    for (int i = 0; i < n; ++i)
    {
        const auto& sc = engine.scenes[(size_t) i];
        const juce::String label = sc.autoAppExe.isNotEmpty() ? (sc.name + "  [" + sc.autoAppExe + "]") : sc.name;
        menu.addItem (label, true, i == engine.currentScene, [this, i] { recallScene (i); });
    }

    menu.addSeparator();
    menu.addItem ("Save current mix as a new scene...", [this] { saveScene (-1); });

    if (juce::isPositiveAndBelow (engine.currentScene, n))
    {
        const int c = engine.currentScene;
        const auto name = engine.scenes[(size_t) c].name;
        menu.addItem ("Update \"" + name + "\" with the current mix", [this, c] { saveScene (c); });
        menu.addItem ("Rename \"" + name + "\"...", [this, c] { renameScene (c); });
        menu.addItem ("Delete \"" + name + "\"...", [this, c] { deleteScene (c); });

        juce::PopupMenu recallMenu;
        const int recall = engine.scenes[(size_t) c].recall;
        for (const auto& [bit, label] : { std::pair<int, const char*> { Session::RecallFaders, "Faders and gain" },
                                          { Session::RecallMutes, "Mutes and solo" },
                                          { Session::RecallSends, "Sends and routing" },
                                          { Session::RecallProcessing, "Processing, plugins and voice pad" } })
            recallMenu.addItem (label, true, (recall & bit) != 0, [this, c, bit = bit]
            {
                if (! juce::isPositiveAndBelow (c, (int) engine.scenes.size()))
                    return;
                auto& r = engine.scenes[(size_t) c].recall;
                if ((r & ~bit) == 0 && (r & bit) != 0)
                {
                    showNote ("A scene has to recall something");
                    return;
                }
                r ^= bit;
                Session::save (engine);
            });
        menu.addSubMenu ("What \"" + name + "\" recalls", recallMenu);

        juce::PopupMenu fadeMenu;
        const int own = engine.scenes[(size_t) c].fadeMs;
        const auto fadeText = [] (int ms) { return ms == 0 ? juce::String ("Off (switch at once)")
                                                           : juce::String (ms / 1000.0, ms % 1000 == 0 ? 0 : 1) + " s"; };
        fadeMenu.addItem ("The default (" + fadeText (AppSettings::get().sceneFadeMs()) + ")", true, own < 0, [this, c]
        {
            if (juce::isPositiveAndBelow (c, (int) engine.scenes.size())) { engine.scenes[(size_t) c].fadeMs = -1; Session::save (engine); }
        });
        for (const int ms : { 0, 500, 1000, 2000, 5000, 10000 })
            fadeMenu.addItem (fadeText (ms), true, own == ms, [this, c, ms]
            {
                if (juce::isPositiveAndBelow (c, (int) engine.scenes.size())) { engine.scenes[(size_t) c].fadeMs = ms; Session::save (engine); }
            });
        menu.addSubMenu ("Fade into \"" + name + "\"", fadeMenu);
    }

    if (n > 0)
    {
        juce::PopupMenu autoMenu;
        const bool autoEnabled = AppSettings::get().autoSceneSwitchEnabled();
        autoMenu.addItem ("Enable automatic foreground app switching", true, autoEnabled, [autoEnabled]
        {
            AppSettings::get().setAutoSceneSwitchEnabled (! autoEnabled);
        });
        autoMenu.addSeparator();

        const auto runningExes = listRunningWindowExes();
        for (int i = 0; i < n; ++i)
        {
            const auto& sc = engine.scenes[(size_t) i];
            juce::PopupMenu scAppMenu;
            scAppMenu.addItem ("None (manual recall only)", true, sc.autoAppExe.isEmpty(), [this, i]
            {
                if (juce::isPositiveAndBelow (i, (int) engine.scenes.size()))
                {
                    engine.scenes[(size_t) i].autoAppExe.clear();
                    Session::save (engine);
                }
            });
            scAppMenu.addItem ("Type .exe name manually...", [this, i] { chooseSceneAutoApp (i); });
            if (! runningExes.empty())
            {
                scAppMenu.addSeparator();
                for (const auto& wexe : runningExes)
                {
                    const juce::String exeStr (wexe.c_str());
                    const bool isCur = sc.autoAppExe.equalsIgnoreCase (exeStr);
                    scAppMenu.addItem (exeStr, true, isCur, [this, i, exeStr]
                    {
                        if (juce::isPositiveAndBelow (i, (int) engine.scenes.size()))
                        {
                            engine.scenes[(size_t) i].autoAppExe = exeStr;
                            Session::save (engine);
                            showNote ("Scene \"" + engine.scenes[(size_t) i].name + "\" linked to " + exeStr);
                        }
                    });
                }
            }
            const juce::String subTitle = sc.autoAppExe.isNotEmpty()
                                        ? (sc.name + " (" + sc.autoAppExe + ")")
                                        : sc.name;
            autoMenu.addSubMenu (subTitle, scAppMenu);
        }
        menu.addSubMenu ("Auto-switch scene for active app/game", autoMenu);
    }

    juce::PopupMenu fade;
    for (const int ms : { 0, 500, 1000, 2000, 5000 })
        fade.addItem (ms == 0 ? juce::String ("Off (switch at once)") : juce::String (ms / 1000.0, ms % 1000 == 0 ? 0 : 1) + " s",
                      true, AppSettings::get().sceneFadeMs() == ms, [ms] { AppSettings::get().setSceneFadeMs (ms); });
    menu.addSubMenu ("Fade time (faders and send levels)", fade);

    menu.addSeparator();
    menu.addItem ("Hotkeys...", [this] { showHotkeys(); });

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (sceneButton).withMinimumWidth (sceneButton.getWidth()));
}

//==============================================================================
// Global hotkeys

void MainComponent::handleHotkey (const GlobalHotkeys::Binding& b, bool down)
{
    using A = GlobalHotkeys::Action;
    auto runSingle = [&] (A action, int idx)
    {
        auto strip = [&]() -> ChannelStrip* { return juce::isPositiveAndBelow (idx, kNumStrips) ? &engine.getStrip (idx) : nullptr; };

        switch (action)
        {
            case A::ToggleMute:
                if (! down) return;
                if (auto* s = strip()) s->mute.store (! s->mute.load());
                break;

            case A::PushToTalk:
                // Open while the key is held, muted again when it's released.
                if (auto* s = strip()) s->mute.store (! down);
                break;

            case A::PlayPad:
                if (down) engine.getSoundboard().trigger (idx);
                else      engine.getSoundboard().release (idx);   // ends a Hold pad
                break;

            case A::StopSounds:
                if (down) engine.getSoundboard().stopAll();
                break;

            case A::ToggleRecord:
                if (down) toggleRecording();
                break;

            case A::SaveReplay:
                if (down) saveReplay();
                break;

            case A::RecallScene:
                if (down) recallScene (idx);
                break;

            case A::Talkback:
                engine.talkbackOn.store (down);
                break;

            case A::ToggleDim:
                if (! down) return;
                engine.monitorDim.store (! engine.monitorDim.load());
                break;

            case A::RecallPadSnapshot:
            {
                if (! down) return;
                bool isBus = false;
                int target = 0, snap = 0;
                GlobalHotkeys::decodePadSnapshot (idx, isBus, target, snap);
                if (! juce::isPositiveAndBelow (snap, VoicePadParams::numSnapshots))
                    return;
                if (isBus)
                {
                    if (juce::isPositiveAndBelow (target, kNumBuses) && engine.getBus (target).active.load())
                        engine.getBus (target).pad.triggerSnapshot (snap);
                }
                else
                {
                    if (juce::isPositiveAndBelow (target, kNumStrips) && engine.getStrip (target).active.load())
                        engine.getStrip (target).pad.triggerSnapshot (snap);
                }
                break;
            }

            case A::Macro:
                break;

            case A::MediaPlayPause:
                if (down) engine.getMediaPlayer().togglePlayPause();
                break;

            case A::MediaNext:
                if (down) engine.getMediaPlayer().next (true);
                break;

            case A::MediaPrev:
                if (down) engine.getMediaPlayer().previous();
                break;

            case A::MediaDmcaToggle:
                if (down) engine.getMediaPlayer().dmcaSafe.store (! engine.getMediaPlayer().dmcaSafe.load());
                break;
        }
    };

    if (b.action == A::Macro)
    {
        for (const auto& step : b.macroSteps)
            if (step.action != A::Macro)
                runSingle (step.action, step.index);
    }
    else
    {
        runSingle (b.action, b.index);
    }

    engine.externalChanges.fetch_add (1);   // mute changes show on the strip
}

// The header doubles as the title bar: drag it to move the window, double-click to maximise.
void MainComponent::mouseDown (const juce::MouseEvent& e)
{
    draggingWindow = headerArea.contains (e.getPosition()) && window() != nullptr && restoreBounds.isEmpty();
    if (draggingWindow)
        windowDragger.startDraggingComponent (window(), e.getEventRelativeTo (window()));
}

void MainComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (draggingWindow)
        windowDragger.dragComponent (window(), e.getEventRelativeTo (window()), nullptr);
}

void MainComponent::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (headerArea.contains (e.getPosition()))
        toggleMaximised();
}

void MainComponent::toggleMaximised()
{
    if (auto* w = window())
    {
        // Maximise to the screen's work area, so the Windows taskbar stays visible
        // (JUCE's full-screen would cover it, and the status bar under it).
        if (! restoreBounds.isEmpty())
        {
            w->getProperties().set ("maximised", false);
            w->setBounds (restoreBounds);
            restoreBounds = {};
        }
        else if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (w->getScreenBounds()))
        {
            restoreBounds = w->getBounds();
            w->getProperties().set ("maximised", true);
            w->setBounds (display->userBounds.toNearestInt());
        }
        const bool maximised = ! restoreBounds.isEmpty();
        setRoundCorners (*w, ! maximised);
        w->resized();
        maximiseDot.setMaximised (maximised);
        maximiseDot.setTooltip (maximised ? "Restore" : "Maximise");
    }
}

//==============================================================================
// WindowDot

WindowDot::WindowDot (Kind k) : juce::Button ({}), kind (k)
{
    setTitle (k == close ? "Close" : k == minimise ? "Minimise" : "Maximise");
    setTooltip (k == close ? "Close (OpenMix keeps running in the tray if that's switched on in Settings)"
                           : k == minimise ? "Minimise" : "Maximise or restore");
    makeClickable (*this);
    setWantsKeyboardFocus (true);
}

void WindowDot::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    OpenMixLookAndFeel::drawWindowButton (g, getLocalBounds().toFloat(), kind == close ? 2 : kind == minimise ? 0 : 1,
                                          maximised, isHighlighted, isDown, hasKeyboardFocus (false));
}

juce::String MainComponent::captureMixText (const juce::Array<int>& fullStrips)
{
    // A scene plus each strip's name plate, so undoing a paste or a rename restores it too
    // (scenes themselves leave names alone).
    auto xml = Session::captureScene (engine);
    for (auto* x : xml->getChildWithTagNameIterator ("Strip"))
    {
        const auto& strip = engine.getStrip (x->getIntAttribute ("index"));
        x->setAttribute ("name", strip.name);
        x->setAttribute ("colour", strip.colour);
        x->setAttribute ("icon", strip.icon);
    }
    for (auto* x : xml->getChildWithTagNameIterator ("Bus"))
    {
        const auto& bus = engine.getBus (x->getIntAttribute ("index"));
        x->setAttribute ("customName", bus.customName);
        x->setAttribute ("colour", bus.colour);
        x->setAttribute ("icon", bus.icon);
    }
    auto text = xml->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
    if (! fullStrips.isEmpty())
    {
        juce::XmlElement copies ("Strips");
        for (int s : fullStrips)
            if (auto c = Session::copyStrip (engine, s))
            {
                c->setAttribute ("index", s);
                copies.addChildElement (c.release());
            }
        text << MixHistory::fullMarker << copies.toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
    }
    return text;
}

// Each slot's plugin and state, to tell whether undo has to reload a strip's plugins.
static juce::String chainKey (const juce::XmlElement& stripCopy)
{
    juce::String key;
    for (auto* xp : stripCopy.getChildWithTagNameIterator ("Slot"))
    {
        juce::PluginDescription d;
        if (auto* pd = xp->getChildElement (0); pd != nullptr && d.loadFromXml (*pd))
            key << xp->getIntAttribute ("index") << ':' << d.createIdentifierString() << ':' << xp->getStringAttribute ("state") << ';';
    }
    return key;
}

static juce::String chainKey (PluginChain& chain)
{
    juce::String key;
    for (int s = 0; s < kNumSlots; ++s)
        if (auto* p = chain.getPlugin (s))
        {
            juce::MemoryBlock state;
            p->getStateInformation (state);
            key << s << ':' << p->getPluginDescription().createIdentifierString() << ':' << state.toBase64Encoding() << ';';
        }
    return key;
}

void MainComponent::undoMix (bool redo)
{
    history.offer (captureMixText());   // a change from the last few hundred ms is a step too
    const auto state = redo ? history.redo() : history.undo();
    auto xml = juce::parseXML (MixHistory::mixPart (state));
    if (xml == nullptr)
    {
        showNote (redo ? "Nothing to redo" : "Nothing to undo");
        return;
    }
    // A paste step: put back each strip as it was then, plugins and their state included.
    if (auto copies = juce::parseXML (MixHistory::fullPart (state)))
    {
        for (auto* c : copies->getChildIterator())
        {
            const int s = c->getIntAttribute ("index", -1);
            if (! juce::isPositiveAndBelow (s, kNumStrips))
                continue;
            if (chainKey (*c) == chainKey (engine.getStrip (s).inserts))
                continue;   // same plugins in the same state: nothing to reload
            console->strips[(size_t) s]->closePluginEditors();
            Session::pasteStrip (*c, engine, s);
        }
        Session::save (engine);
    }
    Session::applyScene (*xml, engine);
    for (auto* x : xml->getChildWithTagNameIterator ("Strip"))
    {
        auto& strip = engine.getStrip (juce::jlimit (0, kNumStrips - 1, x->getIntAttribute ("index")));
        strip.name = x->getStringAttribute ("name", strip.name);
        strip.colour = x->getIntAttribute ("colour", strip.colour);
        strip.icon = juce::jlimit (0, StripIcons::count - 1, x->getIntAttribute ("icon", strip.icon));
    }
    for (auto* x : xml->getChildWithTagNameIterator ("Bus"))
    {
        auto& bus = engine.getBus (juce::jlimit (0, kNumBuses - 1, x->getIntAttribute ("index")));
        bus.customName = x->getStringAttribute ("customName", bus.customName);
        bus.colour = x->getIntAttribute ("colour", bus.colour);
        bus.icon = juce::jlimit (0, StripIcons::count - 1, x->getIntAttribute ("icon", bus.icon));
    }
    for (auto& s : console->strips) if (s->isVisible()) s->refreshFromStrip();
    for (auto& b : console->buses)  if (b->isVisible()) b->refreshFromBus();
    history.settle (captureMixText());
    showNote (redo ? "Redo" : "Undo");
}

//==============================================================================
// Fader groups (DCA): one master fader and mute per link group. It moves the group's level on top of
// each member's own fader, so the members keep their balance and their faders stay where they are.
namespace
{
    class FaderGroupsPanel : public juce::Component, private juce::Timer
    {
    public:
        std::function<int()> getSpill;          // the group spilled on the desk, 0 = none
        std::function<void (int)> setSpill;

        explicit FaderGroupsPanel (MixerEngine& e) : engine (e)
        {
            makeLamp (stripModeBtn, "key");
            makeLamp (busModeBtn,   "key");
            stripModeBtn.setButtonText ("Strip Groups");
            busModeBtn.setButtonText   ("Bus Groups");
            stripModeBtn.onClick = [this] { busMode = false; timerCallback(); resized(); repaint(); };
            busModeBtn.onClick   = [this] { busMode = true;  timerCallback(); resized(); repaint(); };
            addAndMakeVisible (stripModeBtn);
            addAndMakeVisible (busModeBtn);

            for (int g = 1; g <= ChannelStrip::numLinkGroups; ++g)
            {
                auto& c = cols[(size_t) g - 1];
                c.fader.setRange (-60.0, 12.0, 0.1);
                c.fader.setSkewFactorFromMidPoint (-12.0);
                c.fader.setDoubleClickReturnValue (true, 0.0);
                c.fader.setTextBoxStyle (juce::Slider::TextBoxAbove, false, 56, 20);
                c.fader.setTextValueSuffix (" dB");
                c.fader.setTitle ("Group " + juce::String (g) + " fader");
                c.fader.setValue (engine.groupFaderDb[(size_t) g].load(), juce::dontSendNotification);
                c.fader.onValueChange = [this, g, &c]
                {
                    (busMode ? engine.busGroupFaderDb[(size_t) g] : engine.groupFaderDb[(size_t) g])
                        .store ((float) c.fader.getValue());
                };
                addAndMakeVisible (c.fader);

                makeLamp (c.mute, "mutekey");
                c.mute.setClickingTogglesState (true);
                c.mute.setTitle ("Mute group " + juce::String (g));
                c.mute.setToggleState (engine.groupMute[(size_t) g].load(), juce::dontSendNotification);
                c.mute.onClick = [this, g, &c]
                {
                    (busMode ? engine.busGroupMute[(size_t) g] : engine.groupMute[(size_t) g])
                        .store (c.mute.getToggleState());
                };
                addAndMakeVisible (c.mute);

                makeLamp (c.spill, "key");
                c.spill.setClickingTogglesState (false);
                c.spill.setTitle ("Spill group " + juce::String (g));
                c.spill.setTooltip ("Show only this group's strips on the desk. Click again to show every strip.");
                c.spill.onClick = [this, g]
                {
                    if (! busMode && getSpill && setSpill)
                        setSpill (getSpill() == g ? 0 : g);
                    timerCallback();
                };
                addAndMakeVisible (c.spill);
            }
            timerCallback();
            startTimerHz (4);
        }

        static int preferredWidth()  { return ChannelStrip::numLinkGroups * 96 + 24; }
        static int preferredHeight() { return 440; }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.fillAll (t.window);
            g.setFont (Theme::ui (10.0f));
            g.setColour (t.textDim);
            g.drawFittedText (busMode
                                  ? "Put buses in a group from their menu (Link group). A bus group fader moves all its "
                                    "buses together, on top of their own faders."
                                  : "Put strips in a group from their menu (Link group). A group fader moves all its "
                                    "strips together, on top of their own faders.",
                              hint, juce::Justification::centredLeft, 2);
            for (int i = 0; i < ChannelStrip::numLinkGroups; ++i)
            {
                const auto& c = cols[(size_t) i];
                Theme::drawLegend (g, (busMode ? "Bus Group " : "Group ") + juce::String (i + 1), c.legend);
                g.setFont (Theme::ui (10.0f));
                g.setColour (c.members.isEmpty() ? t.textFaint : t.textDim);
                g.drawFittedText (c.members.isEmpty() ? juce::String (busMode ? "No buses" : "No strips") : c.members,
                                  c.namesArea, juce::Justification::centredTop, 3);
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12);
            auto tabs = r.removeFromTop (24);
            stripModeBtn.setBounds (tabs.removeFromLeft (tabs.getWidth() / 2).reduced (0, 0));
            busModeBtn.setBounds   (tabs.withTrimmedLeft (4));
            r.removeFromTop (6);
            hint = r.removeFromTop (30);
            r.removeFromTop (6);
            const int w = r.getWidth() / ChannelStrip::numLinkGroups;
            for (auto& c : cols)
            {
                auto col = r.removeFromLeft (w).reduced (6, 0);
                c.legend = col.removeFromTop (22);
                c.namesArea = col.removeFromTop (40);
                c.mute.setBounds (col.removeFromBottom (24));
                if (! busMode)
                {
                    col.removeFromBottom (4);
                    c.spill.setVisible (true);
                    c.spill.setBounds (col.removeFromBottom (24));
                }
                else
                {
                    c.spill.setVisible (false);
                }
                col.removeFromBottom (6);
                c.fader.setBounds (col);
            }
        }

    private:
        void timerCallback() override
        {
            stripModeBtn.setToggleState (! busMode, juce::dontSendNotification);
            busModeBtn.setToggleState   (busMode,   juce::dontSendNotification);
            bool changed = false;
            for (int g = 1; g <= ChannelStrip::numLinkGroups; ++g)
            {
                auto& c = cols[(size_t) g - 1];
                juce::StringArray names;
                if (busMode)
                {
                    for (int b : engine.getBusDisplayOrder())
                        if (engine.getBus (b).active.load() && engine.getBus (b).linkGroup.load() == g)
                            names.add (engine.getBusName (b));
                }
                else
                {
                    for (int s : engine.getStripDisplayOrder())
                        if (engine.getStrip (s).active.load() && engine.getStrip (s).linkGroup.load() == g)
                            names.add (engine.getStripName (s));
                }
                const auto text = names.joinIntoString (", ");
                changed |= text != c.members;
                c.members = text;
                const float faderVal = (busMode ? engine.busGroupFaderDb[(size_t) g] : engine.groupFaderDb[(size_t) g]).load();
                const bool muteVal   = (busMode ? engine.busGroupMute[(size_t) g]    : engine.groupMute[(size_t) g]).load();
                if (! c.fader.isMouseButtonDown())
                    c.fader.setValue (faderVal, juce::dontSendNotification);
                c.mute.setToggleState (muteVal, juce::dontSendNotification);
                c.spill.setToggleState (! busMode && getSpill && getSpill() == g, juce::dontSendNotification);
            }
            if (changed)
                repaint();
        }

        struct Column
        {
            DbSlider fader { juce::Slider::LinearVertical, juce::Slider::TextBoxAbove };
            StripKey mute { "M" }, spill { "Spill" };
            juce::Rectangle<int> legend, namesArea;
            juce::String members;
        };
        MixerEngine& engine;
        StripKey stripModeBtn, busModeBtn;
        bool busMode = false;
        std::array<Column, ChannelStrip::numLinkGroups> cols;
        juce::Rectangle<int> hint;
    };
}

void MainComponent::showFaderGroups()
{
    if (auto* existing = faderGroupsPanelRef.getComponent())
    {
        if (auto* dlg = existing->findParentComponentOfClass<juce::DialogWindow>())
            dlg->toFront (true);
        return;
    }
    auto* panel = new FaderGroupsPanel (engine);
    faderGroupsPanelRef = panel;
    panel->getSpill = [this] { return console->spillGroup; };
    panel->setSpill = [this] (int g) { setSpillGroup (g); };
    panel->setSize (FaderGroupsPanel::preferredWidth(), FaderGroupsPanel::preferredHeight());

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Fader groups";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::showRouting()
{
    if (auto* existing = routingPanelRef.getComponent())
    {
        if (auto* dlg = existing->findParentComponentOfClass<juce::DialogWindow>())
            dlg->toFront (true);
        return;
    }

    auto* panel = new RoutingPanel (engine);
    routingPanelRef = panel;
    const auto inside = getScreenBounds().reduced (24, 40);
    panel->setSize (juce::jmin (juce::jmax (420, panel->preferredWidth()), inside.getWidth()),
                    juce::jmin (panel->preferredHeight(), inside.getHeight() - 30));

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Routing matrix";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::showMixerMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("Channels & Buses");
    menu.addItem ("Add strip", engine.getNumActiveUserStrips() < kNumUserStrips, false, [this] { console->addStrip(); });
    menu.addItem ("Virtual Cable strip", true, engine.getStrip (kVirtualCableStrip).active.load(), [this]
    {
        engine.setVirtualCableStripActive (! engine.getStrip (kVirtualCableStrip).active.load());
        console->relayout();
        Session::save (engine);
    });
    menu.addItem ("Add bus...", engine.getNumActiveBuses() < kNumBuses, false, [this] { console->addBus(); });
    menu.addSeparator();

    menu.addSectionHeader ("Routing & Groups");
    menu.addItem ("Routing matrix...", [this] { showRouting(); });
    menu.addItem ("Fader groups...", [this] { showFaderGroups(); });
    {
        juce::PopupMenu spill;
        spill.addItem ("Every strip", true, console->spillGroup == 0, [this] { setSpillGroup (0); });
        spill.addSeparator();
        for (int g = 1; g <= ChannelStrip::numLinkGroups; ++g)
            spill.addItem ("Group " + juce::String (g) + " only", true, console->spillGroup == g, [this, g] { setSpillGroup (g); });
        menu.addSubMenu ("Spill a fader group", spill);
    }
    menu.addItem ("Solo before the fader (PFL)", true, engine.soloPreFader.load(), [this]
    {
        engine.soloPreFader.store (! engine.soloPreFader.load());
        showNote (engine.soloPreFader.load() ? "Solo: pre-fader listen (PFL)" : "Solo: after-fader listen (AFL)");
        Session::save (engine);
    });
    menu.addSeparator();

    history.offer (captureMixText());   // so a change made just now can be undone from the menu
    menu.addItem ("Undo (Ctrl+Z)", history.canUndo(), false, [this] { undoMix (false); });
    menu.addItem ("Redo (Ctrl+Y)", history.canRedo(), false, [this] { undoMix (true); });
    menu.addSeparator();

    menu.addSectionHeader ("Scenes & Controls");
    menu.addItem ("Save mix as a new scene...", [this] { saveScene (-1); });
    menu.addItem ("Scenes...", [this] { showSceneMenu(); });
    menu.addItem ("Hotkeys...", [this] { showHotkeys(); });
    menu.addSeparator();

    menu.addItem ("Export Rig Bundle (.openmix)...", [this] { exportRigBundle(); });
    menu.addItem ("Import Rig Bundle (.openmix)...", [this] { importRigBundle(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (mixerMenuButton));
}

void MainComponent::showViewMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("Panels & Media");
    menu.addItem ("Command palette... (Ctrl+K)", [this] { showCommandPalette(); });
    menu.addSeparator();
    menu.addItem ("Sidebar (Ctrl+B)", true, sidebarView.isVisible(), [this] { setSidebarShown (! sidebarView.isVisible()); });
    menu.addItem ("Soundboard (in the sidebar)", true, sidebar.isShown ("soundboard") && sidebarView.isVisible(), [this]
    {
        setSoundboardShown (! (sidebar.isShown ("soundboard") && sidebarView.isVisible()));
    });
    menu.addItem ("Soundboard browser...", [this] { showSoundboardBrowser (-1, 0); });
    menu.addItem ("Media player (in the sidebar)", true, sidebarView.isVisible() && sidebarView.activeTab() == 1, [this]
    {
        if (! sidebarView.isVisible())
            setSidebarShown (true);
        sidebarView.setActiveTab (sidebarView.activeTab() == 1 ? 0 : 1);
    });
    menu.addItem ("Media cinema window...", [this] { if (mediaPanel != nullptr) mediaPanel->openCinemaWindow(); });
    menu.addSeparator();

    menu.addSectionHeader ("Appearance & Meters");
    menu.addItem ("Dark theme", true, Theme::isDark(), [this] { toggleTheme(); });
    menu.addItem ("Fold the desk (Ctrl+Shift+F)", true, Theme::isDeskFolded(), [this] { setDeskFolded (! Theme::isDeskFolded()); });
    menu.addSeparator();
    menu.addItem ("Mini window (mutes and meters, on top)", true, miniWindow != nullptr,
                  [this] { setFloatingShown (FloatingMetersView::Kind::Mini, miniWindow == nullptr); });
    menu.addItem ("Big meters window", true, metersWindow != nullptr,
                  [this] { setFloatingShown (FloatingMetersView::Kind::BigMeters, metersWindow == nullptr); });
    menu.addSeparator();

    menu.addSectionHeader ("Layout & Help");
    {
        juce::PopupMenu secs;
        secs.addItem ("Expand all sections", [this]
        {
            for (auto& s : console->strips) s->setCollapsedMask (s->getCollapsedMask() & ~0x0f, false);   // keeps hidden parts
            for (auto& b : console->buses)  b->setCollapsedMask (b->getCollapsedMask() & ~0x1f, false);
            console->relayout();
        });
        secs.addSeparator();
        secs.addItem ("Collapse all Processing", [this]
        {
            for (auto& s : console->strips) s->setCollapsedMask (s->getCollapsedMask() | StripView::SecProcessing, false);
            for (auto& b : console->buses)  b->setCollapsedMask (b->getCollapsedMask() | BusView::SecProcessing, false);
            console->relayout();
        });
        secs.addItem ("Collapse all Inserts", [this]
        {
            for (auto& s : console->strips) s->setCollapsedMask (s->getCollapsedMask() | StripView::SecInserts, false);
            for (auto& b : console->buses)  b->setCollapsedMask (b->getCollapsedMask() | BusView::SecInserts, false);
            console->relayout();
        });
        secs.addItem ("Collapse all Strip Sends", [this]
        {
            for (auto& s : console->strips) s->setCollapsedMask (s->getCollapsedMask() | StripView::SecSends, false);
            console->relayout();
        });
        secs.addItem ("Collapse all Bus Analysers & Loudness", [this]
        {
            for (auto& b : console->buses)
                b->setCollapsedMask (b->getCollapsedMask() | BusView::SecAnalyser | BusView::SecLoudness, false);
            console->relayout();
        });
        menu.addSubMenu ("Console sections", secs);
    }
    {
        // Desk layouts: order, colours, icons, folded strips and collapsed sections; not the mix.
        juce::PopupMenu layouts, remove;
        const auto files = Session::getLayoutFolder().findChildFiles (juce::File::findFiles, false, "*.xml");
        auto sorted = files;
        std::sort (sorted.begin(), sorted.end(), [] (const juce::File& a, const juce::File& b)
                   { return a.getFileNameWithoutExtension().compareIgnoreCase (b.getFileNameWithoutExtension()) < 0; });
        for (const auto& f : sorted)
        {
            layouts.addItem (f.getFileNameWithoutExtension(), [this, f] { loadLayout (f); });
            remove.addItem (f.getFileNameWithoutExtension(), [this, f]
            {
                f.moveToTrash();
                showNote ("Layout \"" + f.getFileNameWithoutExtension() + "\" moved to the Recycle Bin");
            });
        }
        if (sorted.isEmpty())
            layouts.addItem ("No saved layouts", false, false, [] {});
        layouts.addSeparator();
        layouts.addItem ("Save layout...", [this] { saveLayout(); });
        layouts.addSubMenu ("Delete layout", remove, ! sorted.isEmpty());
        menu.addSubMenu ("Desk layouts", layouts);
    }
    menu.addSeparator();
    menu.addItem ("Shortcuts and gestures (?)", [this] { showShortcuts(); });
    menu.addItem ("Show the tips again", [this] { showFirstRunHints(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (viewMenuButton));
}

void MainComponent::saveLayout()
{
    auto* w = new juce::AlertWindow ("Save desk layout",
                                     "Saves the order of strips and buses, their colours and icons, folded strips "
                                     "and collapsed sections. Levels, routing and plugins are not part of a layout.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", "", "Layout name");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<MainComponent> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        const auto name = juce::File::createLegalFileName (w->getTextEditorContents ("name").trim());
        if (safe == nullptr || result != 1 || name.isEmpty())
            return;
        auto& self = *safe;
        juce::Array<int> stripMasks, busMasks;
        for (auto& s : self.console->strips) stripMasks.add (s->getCollapsedMask());
        for (auto& b : self.console->buses)  busMasks.add (b->getCollapsedMask());
        const auto file = Session::getLayoutFolder().getChildFile (name + ".xml");
        const auto write = [safe, file, stripMasks, busMasks]
        {
            if (safe == nullptr)
                return;
            file.getParentDirectory().createDirectory();
            const bool ok = Session::captureLayout (safe->engine, stripMasks, busMasks)->writeTo (file);
            safe->showNote (ok ? "Layout \"" + file.getFileNameWithoutExtension() + "\" saved"
                               : juce::String ("Could not save the layout"));
        };
        if (! file.existsAsFile())
            return write();
        juce::AlertWindow::showAsync (juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::QuestionIcon)
                                          .withTitle ("Replace layout?")
                                          .withMessage ("A layout named \"" + name + "\" exists. Replace it?")
                                          .withButton ("Replace", 1).withButton ("Cancel", 0).withAssociatedComponent (&self),
                                      [write] (int r) { if (r == 1) write(); });
    }), true);
}

void MainComponent::loadLayout (const juce::File& file)
{
    const auto xml = juce::parseXML (file);
    juce::Array<int> stripMasks, busMasks;
    for (auto& s : console->strips) stripMasks.add (s->getCollapsedMask());
    for (auto& b : console->buses)  busMasks.add (b->getCollapsedMask());
    if (xml == nullptr || ! Session::applyLayout (*xml, engine, stripMasks, busMasks))
    {
        showNote ("\"" + file.getFileNameWithoutExtension() + "\" is not a desk layout");
        return;
    }
    for (int s = 0; s < kNumStrips; ++s) console->strips[(size_t) s]->setCollapsedMask (stripMasks[s], false);
    for (int b = 0; b < kNumBuses; ++b)  console->buses[(size_t) b]->setCollapsedMask (busMasks[b], false);
    if (xml->hasAttribute ("folded"))
        setDeskFolded (xml->getBoolAttribute ("folded"));
    console->relayout();   // also refreshes name plates (colour, icon)
    Session::save (engine);
    showNote ("Layout \"" + file.getFileNameWithoutExtension() + "\" loaded");
}

void MainComponent::showSetupMenu()
{
    auto& settings = AppSettings::get();
    juce::PopupMenu menu;
    menu.addSectionHeader ("Audio Engine");
    menu.addItem ("Audio device...", [this] { showAudioSettings(); });
    menu.addItem ("Restart audio engine\tCtrl+R", [this] { restartAudioEngine (true); });
    menu.addItem ("GPU rendering (smoother animation)", true, gl != nullptr, [this] { setGpuRendering (gl == nullptr); });
    juce::PopupMenu autoRestart;
    const char* const modes[] { "Off", "When the main device stops", "When any device changes" };
    for (int m = 0; m < 3; ++m)
        autoRestart.addItem (modes[m], true, settings.autoRestart() == m, [m] { AppSettings::get().setAutoRestart (m); });
    menu.addSubMenu ("Auto restart audio engine", autoRestart);
    menu.addSeparator();

    menu.addSectionHeader ("Session & Backups");
    menu.addItem ("Load settings...", [this] { loadSettings(); });
    {
        // Session history: autosaved copies, newest first.
        juce::PopupMenu historyMenu;
        const auto now = juce::Time::getCurrentTime();
        for (const auto& f : Session::getHistory (Session::getHistoryFolder()))
        {
            const auto when = Session::historyTime (f);
            const int mins = (int) (now - when).inMinutes();
            const juce::String ago = mins < 1 ? "just now" : mins < 60 ? juce::String (mins) + " min ago"
                                   : mins < 48 * 60 ? juce::String (mins / 60) + " h ago" : juce::String (mins / (24 * 60)) + " days ago";
            const auto label = when.formatted (when.toISO8601 (true).substring (0, 10) == now.toISO8601 (true).substring (0, 10)
                                                   ? "Today %H:%M" : "%d %b %H:%M") + "  (" + ago + ")";
            historyMenu.addItem (label, [this, f, label] { loadSessionFile (f, "the session from " + label); });
        }
        if (historyMenu.getNumItems() == 0)
            historyMenu.addItem ("No saved copies yet (one every 5 minutes while you change things)", false, false, [] {});
        historyMenu.addSeparator();
        historyMenu.addItem ("Open the history folder", [] { Session::getHistoryFolder().createDirectory(); Session::getHistoryFolder().startAsProcess(); });
        menu.addSubMenu ("Session history", historyMenu);
    }
    menu.addItem ("Save settings...", [this] { saveSettings(); });
    juce::PopupMenu onStartup;
    const auto startup = settings.startupSessionFile();
    onStartup.addItem ("Off (start with the last session)", true, startup == juce::File(), []
    {
        AppSettings::get().setStartupSessionFile ({});
    });
    if (startup != juce::File())
        onStartup.addItem (startup.getFileName(), false, true, nullptr);
    onStartup.addItem ("Choose file...", [this] { chooseStartupSettings(); });
    menu.addSubMenu ("Load settings on startup", onStartup);
    menu.addItem ("Reset settings...", [this] { resetSettings(); });
    menu.addSeparator();

    menu.addSectionHeader ("Preferences & Integrations");
    menu.addItem ("Settings...", [this] { showSettings(); });
    menu.addItem ("OBS WebSocket & Remote...", [this] { showSettings (SettingsPanel::Tab::Remote); });
    menu.addItem ("Plugin scan folders...", [this] { showSettings (SettingsPanel::Tab::Plugins); });
    menu.addItem ("Hotkeys...", [this] { showHotkeys(); });
    menu.addSeparator();

    menu.addSectionHeader ("Recording");
    menu.addItem ("Recording options...", [this] { showRecordMenu(); });
    menu.addItem ("Open recordings folder", []
    {
        auto dir = Recorder::getRecordingsFolder();
        dir.createDirectory();
        dir.startAsProcess();
    });
    menu.addSeparator();

    menu.addSectionHeader ("Window & Tray");
    menu.addItem ("Close to system tray", true, settings.closeToTray(), [] { AppSettings::get().setCloseToTray (! AppSettings::get().closeToTray()); });
    menu.addItem ("Run on Windows startup", true, settings.startWithWindows(), [] { AppSettings::get().setStartWithWindows (! AppSettings::get().startWithWindows()); });
    menu.addItem ("Show window on startup", true, ! settings.startMinimized(), [] { AppSettings::get().setStartMinimized (! AppSettings::get().startMinimized()); });
    menu.addItem ("Always on top", true, settings.alwaysOnTop(), [this]
    {
        AppSettings::get().setAlwaysOnTop (! AppSettings::get().alwaysOnTop());
        if (auto* w = window())
            w->setAlwaysOnTop (AppSettings::get().alwaysOnTop());
    });
    menu.addItem ("Lock controls", true, settings.lockControls(), [this]
    {
        AppSettings::get().setLockControls (! AppSettings::get().lockControls());
        applyLock();
        showNote (AppSettings::get().lockControls() ? "Controls locked (Setup > Lock controls to unlock)" : "Controls unlocked");
    });
    menu.addSeparator();
    menu.addItem ("About OpenMix...", [this] { showSettings (SettingsPanel::Tab::About); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (setupMenuButton));
}

void MainComponent::restartAudioEngine (bool fromUser)
{
    auto& dm = engine.getDeviceManager();
    const auto setup = dm.getAudioDeviceSetup();
    dm.closeAudioDevice();
    const auto error = dm.setAudioDeviceSetup (setup, true);
    engine.reopenExternalDevices();
    engine.resetDropoutCounters();
    if (fromUser)
        showNote (error.isEmpty() ? "Audio engine restarted" : "Couldn't reopen the audio device: " + error);
    else if (error.isEmpty())
        showNote ("Audio engine restarted after a device change");
}

void MainComponent::globalFocusChanged (juce::Component* focused)
{
    if (focused != nullptr && AppSettings::get().lockControls() && console->isParentOf (focused))
        grabKeyboardFocus();
}

void MainComponent::applyLock()
{
    const bool locked = AppSettings::get().lockControls();
    console->setInterceptsMouseClicks (! locked, ! locked);   // the desk still scrolls
    if (locked && console->hasKeyboardFocus (true))
        grabKeyboardFocus();
}

// Load / Reset settings restart OpenMix: the file is applied at the next start (Session::load),
// so a half-loaded mix is never possible. A hidden PowerShell waits for this process to exit.
void MainComponent::restartApp()
{
    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    const auto root = UpdateChecker::getStagingRoot();
    root.createDirectory();
    const auto scriptFile = root.getChildFile ("restart-openmix.ps1");

    juce::uint32 pid = 0;
   #ifdef _WIN32
    pid = (juce::uint32) GetCurrentProcessId();
   #endif

    juce::String err;
    if (! scriptFile.replaceWithText (UpdateInstaller::buildRestartHelperScript (pid, exe))
        || ! UpdateInstaller::launchDetachedScript (scriptFile, err))
    {
        showNote ("Couldn't restart OpenMix by itself. Close it and open it again.");
    }
    juce::JUCEApplication::getInstance()->systemRequestedQuit();
}

void MainComponent::loadSettings()
{
    settingsChooser = std::make_unique<juce::FileChooser> ("Load OpenMix settings", juce::File(), "*.xml");
    settingsChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File())
            return;
        loadSessionFile (file, file.getFileName());
    });
}

void MainComponent::loadSessionFile (const juce::File& file, const juce::String& what)
{
    const auto xml = juce::parseXML (file);
    if (xml == nullptr || ! xml->hasTagName ("OpenMixSession"))
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Not an OpenMix settings file",
                                                file.getFileName() + " isn't a file saved by OpenMix.");
        return;
    }
    juce::Component::SafePointer<MainComponent> safe (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::QuestionIcon).withTitle ("Load " + what + "?")
            .withMessage ("OpenMix restarts to load it. Your current settings are kept as session-backup.xml next to the session file.")
            .withButton ("Restart and load", 1).withButton ("Cancel", 0).withAssociatedComponent (this),
        [safe, copy = std::make_shared<juce::XmlElement> (*xml)] (int result)
        {
            if (safe == nullptr || result != 1)
                return;
            if (Session::queueForNextStart (copy.get()))
                safe->restartApp();
            else
                safe->showNote ("Couldn't prepare the settings file");
        });
}

void MainComponent::saveSettings()
{
    settingsChooser = std::make_unique<juce::FileChooser> ("Save OpenMix settings",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("OpenMix settings.xml"), "*.xml");
    settingsChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [this] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File())
            return;
        Session::save (engine);
        Session::flush();
        showNote (Session::getFile().copyFileTo (file.withFileExtension ("xml")) ? "Settings saved to " + file.getFileName()
                                                                                 : "Couldn't save " + file.getFileName());
    });
}

void MainComponent::exportRigBundle()
{
    settingsChooser = std::make_unique<juce::FileChooser> ("Export OpenMix Rig Bundle (.openmix)",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("OpenMix Rig.openmix"), "*.openmix");
    settingsChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [this] (const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == juce::File())
            return;
        if (! file.hasFileExtension (".openmix"))
            file = file.withFileExtension (".openmix");
        juce::String err;
        if (Session::exportRigBundle (engine, file, true, err))
            showNote ("Exported rig bundle: " + file.getFileName());
        else
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Export failed", err);
    });
}

void MainComponent::importRigBundle()
{
    settingsChooser = std::make_unique<juce::FileChooser> ("Import OpenMix Rig Bundle (.openmix)",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.openmix");
    settingsChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File())
            return;
        juce::String err;
        if (Session::importRigBundle (file, engine, err))
        {
            hotkeys.load();
            console->relayout();
            for (auto& s : console->strips) s->refreshFromStrip();
            for (auto& b : console->buses)  b->refreshFromBus();
            console->soundboard.refresh();
            updateSceneButton();
            updateStatus();
            showNote ("Imported rig bundle: " + file.getFileName());
        }
        else
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Import failed", err);
        }
    });
}

void MainComponent::checkAutoSceneSwitch()
{
    if (! AppSettings::get().autoSceneSwitchEnabled() || engine.scenes.empty())
        return;

    bool anyRule = false;
    for (const auto& sc : engine.scenes)
        if (sc.autoAppExe.isNotEmpty())
            anyRule = true;
    if (! anyRule)
        return;

    const auto wexe = getForegroundAppExeName();
    if (wexe.empty())
        return;

    const juce::String fgExe (wexe.c_str());
    if (fgExe.equalsIgnoreCase (lastForegroundExe)
        || fgExe.equalsIgnoreCase ("explorer.exe")
        || fgExe.equalsIgnoreCase ("SearchHost.exe"))
        return;

    lastForegroundExe = fgExe;
    for (int i = 0; i < (int) engine.scenes.size(); ++i)
    {
        if (engine.scenes[(size_t) i].autoAppExe.equalsIgnoreCase (fgExe))
        {
            if (engine.currentScene != i)
            {
                recallScene (i);
                showNote ("Auto-scene \"" + engine.scenes[(size_t) i].name + "\" (" + fgExe + ")");
            }
            break;
        }
    }
}

void MainComponent::chooseSceneAutoApp (int sceneIndex)
{
    if (! juce::isPositiveAndBelow (sceneIndex, (int) engine.scenes.size()))
        return;

    const auto& sc = engine.scenes[(size_t) sceneIndex];
    auto* w = new juce::AlertWindow ("Auto-switch scene \"" + sc.name + "\"",
                                     "Enter the game or application executable name (e.g. VALORANT-Win64-Shipping.exe or obs64.exe). "
                                     "Leave blank to turn off automatic switching for this scene.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("exe", sc.autoAppExe, "Executable (.exe)");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<MainComponent> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, sceneIndex] (int result)
    {
        if (safe == nullptr || result != 1 || ! juce::isPositiveAndBelow (sceneIndex, (int) safe->engine.scenes.size()))
            return;
        auto exe = w->getTextEditorContents ("exe").trim();
        if (exe.isNotEmpty() && ! exe.endsWithIgnoreCase (".exe"))
            exe += ".exe";
        safe->engine.scenes[(size_t) sceneIndex].autoAppExe = exe;
        Session::save (safe->engine);
        safe->showNote (exe.isNotEmpty()
                            ? ("Scene \"" + safe->engine.scenes[(size_t) sceneIndex].name + "\" linked to " + exe)
                            : ("Cleared auto-app link on \"" + safe->engine.scenes[(size_t) sceneIndex].name + "\""));
    }), true);
}

void MainComponent::chooseStartupSettings()
{
    settingsChooser = std::make_unique<juce::FileChooser> ("Settings to load on startup", juce::File(), "*.xml");
    settingsChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File())
            return;
        if (! Session::isSessionFile (file))
        {
            showNote (file.getFileName() + " isn't an OpenMix settings file");
            return;
        }
        AppSettings::get().setStartupSessionFile (file);
        showNote ("OpenMix will start with " + file.getFileName());
    });
}

void MainComponent::resetSettings()
{
    juce::Component::SafePointer<MainComponent> safe (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::WarningIcon).withTitle ("Reset settings?")
            .withMessage ("OpenMix restarts with a fresh desk: default strips and buses, no plugins or scenes. "
                          "Your current settings are kept as session-backup.xml, so you can load them again.")
            .withButton ("Restart and reset", 1).withButton ("Cancel", 0).withAssociatedComponent (this),
        [safe] (int result)
        {
            if (safe == nullptr || result != 1)
                return;
            if (Session::queueForNextStart (nullptr))
                safe->restartApp();
            else
                safe->showNote ("Couldn't reset the settings");
        });
}

void MainComponent::stepScene (int delta)
{
    const int n = (int) engine.scenes.size();
    if (n == 0)
    {
        showNote ("No scenes yet. Press New to save the current mix as one.");
        return;
    }
    const int from = juce::isPositiveAndBelow (engine.currentScene, n) ? engine.currentScene : (delta > 0 ? -1 : n);
    recallScene ((from + delta + n) % n);
}

void MainComponent::showHotkeys()
{
    juce::Array<int> active;
    for (int s : engine.getStripDisplayOrder())
        if (engine.getStrip (s).active.load())
            active.add (s);

    juce::StringArray bNames;
    for (int b = 0; b < kNumBuses; ++b)
        bNames.add (engine.getBusName (b));

    juce::Array<int> activeBuses;
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
            activeBuses.add (b);

    auto* panel = new HotkeysPanel (hotkeys, stripNames(), active, sceneNames(), bNames, activeBuses);

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Hotkeys";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = false;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::showSoundboardBrowser (int targetPad, int page)
{
    if (soundboardBrowserWindow != nullptr)
    {
        if (auto* browser = dynamic_cast<SoundboardBrowser*> (soundboardBrowserWindow->getContentComponent()))
            browser->setTargetPad (targetPad, page);
        soundboardBrowserWindow->toFront (true);
        return;
    }

    auto* panel = new SoundboardBrowser (engine, targetPad, page, [this]
    {
        if (console != nullptr)
            console->soundboard.refresh();
        Session::save (engine);
    });

    const auto inside = getScreenBounds().reduced (24, 40);
    panel->setSize (juce::jmin (820, inside.getWidth()),
                    juce::jmin (620, inside.getHeight() - 30));

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Soundboard Browser - Myinstants & Cache";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    soundboardBrowserWindow = o.launchAsync();
}

void MainComponent::resized()
{
    auto r = getLocalBounds();

    // Menu bar, left to right: name | Mixer View Setup | scene stepper (centre) |
    // Record, its options, Replay, Soundboard, update (right).
    headerArea = r.removeFromTop (44);
    auto header = headerArea.reduced (consolePad(), 0);
    constexpr int h = 28;
    header.removeFromLeft (126);

    for (auto* b : { &mixerMenuButton, &viewMenuButton, &setupMenuButton })
    {
        const int w = textWidthPx (Theme::ui (12.0f, true), b->getButtonText()) + 34;
        b->setBounds (header.removeFromLeft (w).withSizeKeepingCentre (w, h));
        header.removeFromLeft (6);
    }
    header.removeFromLeft (Theme::s2);

    const bool narrowHeader = getWidth() < 1140;
    const int updateW     = narrowHeader ? 104 : 124;
    const int soundboardW = narrowHeader ? 92  : 104;
    const int replayW     = narrowHeader ? 88  : 100;
    const int recordW     = narrowHeader ? 80  : 92;
    for (auto* d : { &closeDot, &maximiseDot, &minimiseDot })
    {
        const int w = OpenMixLookAndFeel::windowButtonW + 2;
        d->setBounds (header.removeFromRight (w).withSizeKeepingCentre (w, OpenMixLookAndFeel::windowButtonH));
        header.removeFromRight (d == &minimiseDot ? Theme::s3 : 0);
    }
    if (updateButton.isVisible())
    {
        updateButton.setBounds (header.removeFromRight (updateW).withSizeKeepingCentre (updateW, h));
        header.removeFromRight (Theme::s1);
    }
    soundboardButton.setBounds (header.removeFromRight (soundboardW).withSizeKeepingCentre (soundboardW, h));
    header.removeFromRight (Theme::s3);
    transportDividerX = header.getRight() + Theme::s3 / 2;
    replayButton.setBounds (header.removeFromRight (replayW).withSizeKeepingCentre (replayW, h));
    header.removeFromRight (Theme::s1);
    recordMenuButton.setBounds (header.removeFromRight (h).withSizeKeepingCentre (h, h));
    header.removeFromRight (2);
    recordButton.setBounds (header.removeFromRight (recordW).withSizeKeepingCentre (recordW, h));
    header.removeFromRight (Theme::s3);
    const int foldW = narrowHeader ? 52 : 60;
    foldButton.setBounds (header.removeFromRight (foldW).withSizeKeepingCentre (foldW, h));
    header.removeFromRight (Theme::s3);
    if (talkButton.isVisible())
    {
        const int talkW = narrowHeader ? 56 : 64;
        talkButton.setBounds (header.removeFromRight (talkW).withSizeKeepingCentre (talkW, h));
        header.removeFromRight (Theme::s3);
    }

    // Scene stepper in the middle of what's left.
    const int minStepperW = 2 * h + 80 + 2 * 56 + 4 * Theme::s1 + Theme::s2;
    const bool showStepper = header.getWidth() >= minStepperW;
    for (auto* b : std::initializer_list<juce::Component*> { &scenePrevButton, &sceneButton, &sceneNextButton, &sceneStoreButton, &sceneNewButton })
        b->setVisible (showStepper);
    if (showStepper)
    {
        const int sceneW = juce::jlimit (80, 220, header.getWidth() - 2 * h - 2 * 56 - 4 * Theme::s1 - Theme::s2);
        const int stepperW = h + Theme::s1 + sceneW + Theme::s1 + h + Theme::s2 + 56 + Theme::s1 + 56;
        auto stepper = header.withSizeKeepingCentre (juce::jmin (stepperW, header.getWidth()), h);
        scenePrevButton.setBounds (stepper.removeFromLeft (h));
        stepper.removeFromLeft (Theme::s1);
        sceneButton.setBounds (stepper.removeFromLeft (sceneW));
        stepper.removeFromLeft (Theme::s1);
        sceneNextButton.setBounds (stepper.removeFromLeft (h));
        stepper.removeFromLeft (Theme::s2);
        sceneStoreButton.setBounds (stepper.removeFromLeft (56));
        stepper.removeFromLeft (Theme::s1);
        sceneNewButton.setBounds (stepper.removeFromLeft (56));
    }
    r.removeFromTop (Theme::s2);

    if (showBanner)
    {
        bannerArea = r.removeFromTop (52).reduced (consolePad(), 0);
        fixButton.setBounds (bannerArea.withTrimmedLeft (bannerArea.getWidth() - 176).reduced (Theme::s3, 11));
        r.removeFromTop (Theme::s2);
    }
    else
    {
        bannerArea = {};
    }

    // Bottom status bar: LIVE pill, CPU load meter, status badges, clickable remote service chips,
    // and the right-aligned audio device capsule (opens Audio settings).
    {
        auto bar = r.removeFromBottom (40);
        statusBar.setBounds (bar);
        const int maxRight = juce::jmin (580, bar.getWidth() * 50 / 100);
        const int pillW = statusDisplay.idealWidth (maxRight);
        const bool showAudioPill = bar.getWidth() > 380;
        statusDisplay.setVisible (showAudioPill);
        if (showAudioPill)
        {
            statusDisplay.setBounds (bar.withLeft (bar.getRight() - consolePad() - pillW)
                                        .withRight (bar.getRight() - consolePad())
                                        .withSizeKeepingCentre (pillW, 26));
            statusDisplay.toFront (false);
            statusBar.setReservedRight (pillW + 16);
        }
        else
        {
            statusBar.setReservedRight (0);
        }
    }
    r.removeFromBottom (Theme::s2);

    // Sidebar: shown when wanted and the desk still fits beside it (else the window is too
    // narrow and it steps aside, unless it was opened by hand there). When a widened sidebar
    // would crowd a narrowed window, fit it back toward minW before hiding or cramping the desk.
    {
        auto& animator = juce::Desktop::getInstance().getAnimator();
        animator.cancelAnimation (&consoleView, false);
        animator.cancelAnimation (&sidebarView, false);
        sidebarView.setAlpha (1.0f);
        const int prefSideW = SideBar::width();
        const int minDeskW = console->minimumWidth();
        const int margin = 2 * Theme::s2;
        const bool roomAtMin = r.getWidth() - SideBar::minW - margin >= minDeskW;
        if (r.getWidth() - prefSideW - margin >= minDeskW)
            sidebarPinned = false;
        const bool show = AppSettings::get().sidebarShown() && (roomAtMin || sidebarPinned);
        sidebarView.setVisible (show);
        soundboardButton.setToggleState (show, juce::dontSendNotification);
        if (show)
        {
            const int sideW = roomAtMin
                ? juce::jlimit (SideBar::minW, prefSideW, r.getWidth() - minDeskW - margin)
                : juce::jmin (prefSideW, juce::jmax (SideBar::minW, (r.getWidth() - margin) * 58 / 100));
            // A panel floating clear of the desk, the header, the status bar and the window's edge.
            const auto area = r.removeFromRight (juce::jmin (sideW, r.getWidth() - Theme::s2) + Theme::s2).withTrimmedRight (Theme::s2);
            r.removeFromRight (Theme::s2);
            sidebarView.setBounds (area);
            const int vpH = sidebarView.viewportAvailableHeight (area.getHeight());
            const int contentH = sidebar.contentHeight (area.getWidth());
            const bool scroll = contentH > vpH;
            sidebar.setSize (area.getWidth() - (scroll ? sidebarView.getScrollBarThickness() + 2 : 0),
                             juce::jmax (vpH, contentH));
            sidebar.resized();   // a section may have been switched on or off at the same size
        }
    }
    consoleView.setBounds (r);
    const int minW = console->minimumWidth();
    console->setSize (juce::jmax (r.getWidth() - (r.getHeight() < console->minimumHeight() ? consoleView.getScrollBarThickness() : 0), minW),
                      juce::jmax (r.getHeight() - (r.getWidth() < minW ? consoleView.getScrollBarThickness() : 0),
                                  console->minimumHeight()));
    if (commandPalette != nullptr)
        commandPalette->setBounds (getLocalBounds());
}
