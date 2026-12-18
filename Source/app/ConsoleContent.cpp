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
#include "app/MainComponentHelpers.h"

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
    int nA = 0, nB = 0, foldedBuses = 0;
    const int foldedBusW = BusView::foldedWidth (engine);
    for (int b = 0; b < kNumBuses; ++b)
        if (engine.getBus (b).active.load())
        {
            (engine.isVirtualBus (b) ? nB : nA)++;
            if (buses[(size_t) b]->isFolded()) ++foldedBuses;
        }
    const int gap = (nA > 0 && nB > 0) ? groupGap() : 0;
    const int desk = ns * StripView::minWidth() - foldedSaving + (ns - 1) * stripGap() + inputGroupGap
                   + sectionGap()
                   + juce::jmax (foldedBuses * foldedBusW + (nb - foldedBuses) * BusView::minWidth() + (nb - 1) * stripGap() + gap, 150);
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

    const auto outline = [&] (const auto& view, DeskEvents::Glow glow)
    {
        if (view->isVisible() && g.clipRegionIntersects (view->getBounds().expanded (3)))
            DeskEvents::drawGlow (g, view->getBounds().toFloat(), glow);
    };
    for (int i = 0; i < kNumStrips; ++i)
        if (DeskEvents::hoverStrip == i)
            outline (strips[(size_t) i], DeskEvents::Glow::Source);
        else if ((DeskEvents::litStrips & (1u << i)) != 0)
            outline (strips[(size_t) i], DeskEvents::Glow::Target);
    for (int b = 0; b < kNumBuses; ++b)
        if (DeskEvents::dropBus == b)
            outline (buses[(size_t) b], DeskEvents::Glow::Drop);
        else if (DeskEvents::hoverBus == b)
            outline (buses[(size_t) b], DeskEvents::Glow::Source);
        else if ((DeskEvents::litBuses & (1u << b)) != 0)
            outline (buses[(size_t) b], DeskEvents::Glow::Target);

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
    int nA = 0, nB = 0, foldedBuses = 0;
    const int foldedBusW = BusView::foldedWidth (engine);
    for (int b = 0; b < kNumBuses; ++b)
        if (engine.getBus (b).active.load())
        {
            (engine.isVirtualBus (b) ? nB : nA)++;
            if (buses[(size_t) b]->isFolded()) ++foldedBuses;
        }
    const int busGroupGap = (nA > 0 && nB > 0) ? groupGap() : 0;

    const int openBuses = nb - foldedBuses;
    fixedW += foldedBuses * foldedBusW;
    const int avail = r.getWidth() - sectionGap() - soundW - (juce::jmax (1, nVisible) - 1) * stripGap() - inputGroupGap
                    - (nb - 1) * stripGap() - busGroupGap - fixedW;
    const int unit = avail * 2 / juce::jmax (1, flexHalves + 2 * openBuses);
    const int stripW = juce::jlimit (StripView::minWidth(), StripView::maxWidth(), unit);
    const auto widthOf = [&] (int s) { return strips[(size_t) s]->columnWidth (stripW, foldedW); };
    int flexW = 0;
    for (int s = 0; s < kNumStrips; ++s)
        if (auto& v = *strips[(size_t) s]; v.isVisible() && ! v.isFolded() && ! v.isHidden (StripView::WidthNarrow))
            flexW += widthOf (s);
    const int busW = juce::jlimit (BusView::minWidth(), BusView::maxWidth(), (avail - flexW) / juce::jmax (1, openBuses));
    const auto busWidth = [&] (int b) { return buses[(size_t) b]->isFolded() ? foldedBusW : busW; };
    int aW = juce::jmax (0, nA - 1) * stripGap();
    int bW = juce::jmax (0, nB - 1) * stripGap();
    for (int b = 0; b < kNumBuses; ++b)
        if (engine.getBus (b).active.load())
            (engine.isVirtualBus (b) ? bW : aW) += busWidth (b);

    const int virtualStripW = hasVirtualStrip ? widthOf (kVirtualCableStrip) : 0;
    int userStripsW = 0;
    for (int s = 0; s < kNumUserStrips; ++s)
        if (strips[(size_t) s]->isVisible())
            userStripsW += widthOf (s) + (userStripsW > 0 ? stripGap() : 0);
    const int inputsW = virtualStripW + inputGroupGap + userStripsW;
    const int outputsW = juce::jmax (aW + bW + busGroupGap, 150);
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
        place (*buses[(size_t) b], r.removeFromLeft (busWidth (b)));
        r.removeFromLeft (stripGap());
        ++placed;
    }
}
