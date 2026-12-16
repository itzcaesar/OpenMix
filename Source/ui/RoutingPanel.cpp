#include "ui/RoutingPanel.h"
#include "app/Session.h"
#include "ui/DeskEvents.h"
#include "ui/Theme.h"

static juce::String levelText (double v)
{
    return v <= -60.0 ? juce::String ("-inf") : (v > 0.05 ? "+" : "") + juce::String (v, 1);
}

RoutingPanel::RoutingPanel (MixerEngine& e) : engine (e)
{
    setTitle ("Routing matrix");
    rebuild();
    startTimerHz (5);
}

RoutingPanel::~RoutingPanel()
{
    stopTimer();
}

juce::String RoutingPanel::buildLayoutKey() const
{
    juce::String key;
    for (int s : engine.getStripDisplayOrder())
        if (engine.getStrip (s).active.load())
            key << "s" << s << ":" << engine.getStripName (s) << "|";
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
            key << "b" << b << ":" << engine.getBusName (b) << "|";
    return key;
}

std::atomic<bool>& RoutingPanel::onFlag (const Cell& c)
{
    return isStripRow (c.row) ? engine.getStrip (c.row).busOn[c.bus]
                              : engine.getBus (c.row - kNumStrips).feedOn[(size_t) c.bus];
}

std::atomic<float>& RoutingPanel::levelDb (const Cell& c)
{
    return isStripRow (c.row) ? engine.getStrip (c.row).sendDb[c.bus]
                              : engine.getBus (c.row - kNumStrips).feedDb[(size_t) c.bus];
}

void RoutingPanel::rebuild()
{
    rows.clear(); columns.clear(); rowNames.clear(); cells.clear();
    layoutKey.clear();

    for (int s : engine.getStripDisplayOrder())
        if (engine.getStrip (s).active.load())
        {
            rows.push_back (s);
            rowNames.push_back (engine.getStripName (s));
        }
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
        {
            rows.push_back (kNumStrips + b);
            columns.push_back (b);
            rowNames.push_back (engine.getBusName (b));
        }

    layoutKey = buildLayoutKey();

    for (const int row : rows)
        for (const int bus : columns)
        {
            if (! isStripRow (row) && row - kNumStrips == bus)
                continue;   // a bus never feeds itself

            auto cell = std::make_unique<Cell>();
            cell->row = row;
            cell->bus = bus;
            auto* c = cell.get();
            const juce::String from = rowNames[(size_t) (std::find (rows.begin(), rows.end(), row) - rows.begin())];

            cell->key = std::make_unique<StripKey> (engine.getBusName (bus));
            makeLamp (*cell->key, "key");
            cell->key->setClickingTogglesState (true);
            cell->key->setTitle (from + " to " + engine.getBusName (bus));
            if (isStripRow (row))
                cell->key->onSecondary = [this, row, bus]
                {
                    juce::PopupMenu menu;
                    menu.addItem (1, "Never send to " + engine.getBusName (bus), true, engine.getStrip (row).protects (bus));
                    juce::Component::SafePointer<RoutingPanel> safe (this);
                    menu.showMenuAsync (juce::PopupMenu::Options(), [safe, row, bus] (int choice)
                    {
                        if (safe == nullptr || choice != 1) return;
                        auto& e = safe->engine;
                        if (! e.getStrip (row).active.load() || ! e.getBus (bus).active.load()) return;
                        e.setRouteProtected (row, bus, ! e.getStrip (row).protects (bus));
                        safe->sync();
                        Session::save (e);
                    });
                };
            cell->key->onClick = [this, c]
            {
                const bool on = c->key->getToggleState();
                if (isStripRow (c->row))
                {
                    if (engine.blockedDestination (c->row, c->bus) >= 0)
                    {
                        syncValues();
                        return;
                    }
                    engine.getStrip (c->row).setSend (c->bus, on);
                }
                else if (! engine.setBusFeed (c->row - kNumStrips, c->bus, on))
                {
                    c->key->setToggleState (false, juce::dontSendNotification);
                    DeskEvents::showToast ("Cannot route " + engine.getBusName (c->row - kNumStrips) + " to "
                                           + engine.getBusName (c->bus) + ". This would create a loop.");
                }
                engine.externalChanges.fetch_add (1);   // strips and buses redraw their keys
                sync();
            };
            addAndMakeVisible (*cell->key);

            cell->knob = std::make_unique<DbSlider>();
            auto& k = *cell->knob;
            k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
            k.setRange (-60.0, 12.0, 0.1);
            k.setSkewFactorFromMidPoint (-12.0);
            k.setDoubleClickReturnValue (true, 0.0);
            k.setMouseDragSensitivity (160);
            k.customRangeHint = "-60 .. +12 dB";
            k.textFromValueFunction = [] (double v) { return levelText (v) + " dB"; };
            k.valueFromTextFunction = [] (const juce::String& s)
            {
                return s.trim().startsWithIgnoreCase ("-inf") ? -60.0 : s.trim().trimCharactersAtStart ("+ ").getDoubleValue();
            };
            k.setTitle (from + " to " + engine.getBusName (bus) + " level");
            makeClickable (k);
            k.onValueChange = [this, c]
            {
                levelDb (*c).store ((float) c->knob->getValue());
                c->knob->setTooltip (levelText (c->knob->getValue()) + " dB. Right-click to type a value, double-click for 0 dB.");
            };
            addAndMakeVisible (k);

            cells.push_back (std::move (cell));
        }

    syncValues();
    resized();
}

void RoutingPanel::sync()
{
    // Strips or buses added, removed or renamed while the window is open: rebuild the grid.
    if (buildLayoutKey() != layoutKey)
    {
        rebuild();
        repaint();
        return;
    }

    syncValues();
}

void RoutingPanel::syncValues()
{
    for (auto& c : cells)
    {
        const int blocked = isStripRow (c->row) ? engine.blockedDestination (c->row, c->bus) : -1;
        if (blocked >= 0)
        {
            const bool direct = blocked == c->bus;
            const auto reason = direct ? "Never send to " + engine.getBusName (blocked) + ". Right-click or press M to unlock."
                                       : "This bus feeds " + engine.getBusName (blocked) + ". The send is held while that path exists.";
            c->key->setButtonText (direct ? "LOCK" : "HELD");
            c->key->setToggleState (false, juce::dontSendNotification);
            c->key->setDescription (reason);
            c->key->setTooltip (reason);
            c->key->setAlpha (0.75f);
            c->knob->setEnabled (false);
            continue;
        }
        c->key->setButtonText (engine.getBusName (c->bus));
        const bool on = onFlag (*c).load();
        c->key->setToggleState (on, juce::dontSendNotification);

        const bool loops = ! isStripRow (c->row) && ! on && engine.busFeedWouldLoop (c->row - kNumStrips, c->bus);
        // Leave the button focusable so keyboard users hear the reason.
        c->key->setDescription (loops ? "Unavailable. This connection would create a feedback loop." : "");
        c->key->setAlpha (loops ? 0.55f : 1.0f);
        c->key->setTooltip (loops ? "Not available: " + engine.getBusName (c->bus) + " already feeds "
                                        + engine.getBusName (c->row - kNumStrips) + ", so this would make a loop."
                                  : isStripRow (c->row) ? juce::String ("Toggle send. Right-click or press M for routing protection.")
                                                       : juce::String ("Feed this bus into another bus."));
        c->knob->setEnabled (! loops);

        if (! c->knob->isMouseButtonDown())
            c->knob->setValue (levelDb (*c).load(), juce::dontSendNotification);
        c->knob->setTooltip (levelText (c->knob->getValue()) + " dB. Double-click or Home for 0 dB.");
    }
}

RoutingPanel::Metrics RoutingPanel::layoutMetrics() const
{
    Metrics m;
    const int w = juce::jmax (preferredWidth(), getWidth());
    const int nCols = (int) columns.size();
    m.nameW = juce::jlimit (96, 180, juce::roundToInt ((float) (w - pad * 2) * 0.22f));
    const int availW = juce::jmax (1, w - pad * 2 - m.nameW);
    m.cellW = nCols > 0 ? juce::jmax (64, availW / nCols) : cellWidth;

    const int nRows = (int) rows.size();
    const int strips = (int) std::count_if (rows.begin(), rows.end(), [this] (int r) { return isStripRow (r); });
    const bool hasGap = strips > 0 && strips < nRows;
    const int availH = juce::jmax (1, getHeight() - pad * 2 - headerHeight - 40);
    if (nRows > 0 && getHeight() > 0)
        m.rowH = juce::jlimit (26, 48, (int) ((float) availH / ((float) nRows + (hasGap ? 0.5f : 0.0f))));
    m.gapH = hasGap ? m.rowH / 2 : 0;
    return m;
}

int RoutingPanel::preferredWidth() const
{
    return pad * 2 + nameWidth + (int) columns.size() * cellWidth;
}

int RoutingPanel::preferredHeight() const
{
    const int strips = (int) std::count_if (rows.begin(), rows.end(), [this] (int r) { return isStripRow (r); });
    const int gap = strips > 0 && strips < (int) rows.size() ? rowHeight / 2 : 0;
    return pad * 2 + headerHeight + (int) rows.size() * rowHeight + gap + 40;
}

void RoutingPanel::resized()
{
    const auto m = layoutMetrics();
    int y = pad + headerHeight;
    bool inBuses = false;
    for (const int row : rows)
    {
        if (! isStripRow (row) && ! inBuses)
        {
            inBuses = true;
            if (row != rows.front())
                y += m.gapH;   // gap before the bus rows
        }
        for (size_t col = 0; col < columns.size(); ++col)
            for (auto& c : cells)
                if (c->row == row && c->bus == columns[col])
                {
                    auto area = juce::Rectangle<int> (pad + m.nameW + (int) col * m.cellW, y, m.cellW, m.rowH).reduced (3, 4);
                    c->knob->setBounds (area.removeFromRight (area.getHeight()));
                    area.removeFromRight (2);
                    c->key->setBounds (area);
                }
        y += m.rowH;
    }
}

void RoutingPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto m = layoutMetrics();
    g.fillAll (t.window);

    // Column headers: the destination bus.
    g.setFont (Theme::ui (12.0f, true));
    g.setColour (t.textDim);
    g.drawText ("FROM", pad, pad, m.nameW, headerHeight, juce::Justification::centredLeft);
    for (size_t col = 0; col < columns.size(); ++col)
        g.drawText ("TO " + engine.getBusName (columns[col]).toUpperCase(),
                    pad + m.nameW + (int) col * m.cellW, pad, m.cellW, headerHeight, juce::Justification::centred, true);

    int y = pad + headerHeight;
    bool inBuses = false;
    for (size_t i = 0; i < rows.size(); ++i)
    {
        const int row = rows[i];
        if (! isStripRow (row) && ! inBuses)
        {
            inBuses = true;
            if (i > 0)
                y += m.gapH;
        }
        g.setColour (t.line);
        g.fillRect (pad, y, getWidth() - pad * 2, 1);
        g.setColour (t.text);
        g.setFont (Theme::ui (13.0f, ! isStripRow (row)));
        g.drawText (rowNames[i], pad, y, m.nameW - 8, m.rowH, juce::Justification::centredLeft, true);
        y += m.rowH;
    }

    g.setColour (t.textDim);
    g.setFont (Theme::ui (12.0f));
    g.drawFittedText ("Right-click a strip send or press M to protect it. LOCK blocks the send. HELD means a bus feed would reach a protected bus.",
                      pad, y + 8, getWidth() - pad * 2, 30, juce::Justification::topLeft, 2);
}
