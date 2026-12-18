#include "ui/RoutingPanel.h"
#include "ui/RoutingPresets.h"
#include "app/AppSettings.h"
#include "app/Session.h"
#include "ui/DeskEvents.h"
#include "ui/Theme.h"

static juce::String levelText (double v)
{
    return v <= -60.0 ? juce::String ("-inf") : (v > 0.05 ? "+" : "") + juce::String (v, 1);
}

static juce::String traceBusName (MixerEngine&, int);

class RoutingPanel::PresetEditor final : public juce::Component
{
public:
    explicit PresetEditor (RoutingPanel& panel) : owner (panel), engine (panel.engine)
    {
        setOpaque (true);
        preset.addItemList ({ "Gaming", "Streaming", "Podcast", "Voice Call" }, 1);
        preset.setTitle ("Routing preset");
        preset.setSelectedId (1, juce::dontSendNotification);
        preset.onChange = [this] { update(); };
        addAndMakeVisible (preset);
        for (size_t i = 0; i < outputs.size(); ++i)
        {
            auto& box = outputs[i];
            box.setTitle (headings[i]);
            box.addItem ("Skip", 1);
            for (int b : engine.getBusDisplayOrder())
                if (engine.getBus (b).active.load()) box.addItem (traceBusName (engine, b), b + 2);
            const int slot = i == 0 ? 0 : i == 1 ? 3 : 4;
            box.setSelectedId (engine.getBus (slot).active.load() && engine.isVirtualBus (slot) == (i != 0)
                                   ? slot + 2 : 1, juce::dontSendNotification);
            box.onChange = [this] { update(); };
            addAndMakeVisible (box);
        }
        for (int s : engine.getStripDisplayOrder())
        {
            const auto& strip = engine.getStrip (s);
            if (! strip.active.load()) continue;
            inputs.push_back (s);
            auto& box = roles[(size_t) s];
            const auto name = engine.getStripName (s);
            box.setTitle (name + " role");
            box.addItemList ({ "Keep sends", "Microphone", "Game / app", "Caller", "Private" }, 1);
            box.setSelectedId ((int) RoutingPresets::suggest (strip, name), juce::dontSendNotification);
            box.setEnabled (! strip.editLocked (ControlLocks::Routing));
            box.onChange = [this] { update(); };
            addAndMakeVisible (box);
        }
        cancel.onClick = [this] { owner.showPresets (false); };
        apply.onClick = [this]
        {
            if (owner.buildLayoutKey() != owner.layoutKey || AppSettings::get().lockControls())
            {
                owner.showPresets (false);
                return;
            }
            update();
            const int changed = plan.changes (engine, true);
            if (changed == 0) return;
            owner.showPresets (false);
            DeskEvents::showToast ("Updated " + juce::String (changed) + " sends. Ctrl+Z undoes this mix change.");
        };
        makeButtonVariant (apply, "primary");
        addAndMakeVisible (apply);
        addAndMakeVisible (cancel);
        update();
    }

    void update()
    {
        plan.mode = (RoutingPresets::Mode) preset.getSelectedId();
        for (size_t i = 0; i < outputs.size(); ++i)
            plan.buses[i] = outputs[i].getSelectedId() - 2;
        for (int s : inputs)
        {
            auto& box = roles[(size_t) s];
            box.setEnabled (! engine.getStrip (s).editLocked (ControlLocks::Routing));
            plan.roles[(size_t) s] = (RoutingPresets::Role) box.getSelectedId();
        }
        message = plan.problem (engine);
        if (AppSettings::get().lockControls()) message = "Unlock the desk to apply a preset.";
        const int n = message.isEmpty() ? plan.changes (engine) : 0;
        apply.setEnabled (n > 0);
        if (message.isEmpty())
        {
            if (plan.buses[2] < 0 && plan.mode != RoutingPresets::Mode::VoiceCall)
                message = "Capture skipped. Add a virtual bus with + Bus or choose one above.";
            else
                message = juce::String (n) + " send changes. Levels, devices and skipped buses stay as they are.";
        }
        repaint();
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        const int left = r.getX(), width = r.getWidth();
        const int nameW = width / 5, roleW = juce::jmin (145, width / 4);
        const int colW = (width - nameW - roleW) / 3;
        preset.setBounds (r.removeFromTop (29).removeFromLeft (juce::jmin (160, width / 3)));
        r.removeFromTop (28);
        const auto head = r.removeFromTop (27);
        for (int i = 0; i < 3; ++i)
            outputs[(size_t) i].setBounds (left + nameW + roleW + colW * i + 2, head.getY(), colW - 4, head.getHeight());
        auto actions = r.removeFromBottom (30);
        apply.setBounds (actions.removeFromRight (104));
        actions.removeFromRight (6);
        cancel.setBounds (actions.removeFromRight (76));
        status = actions.withTrimmedRight (6);
        const int h = juce::jmin (38, r.getHeight() / juce::jmax (1, (int) inputs.size()));
        for (int s : inputs)
            roles[(size_t) s].setBounds (r.removeFromTop (h).withTrimmedLeft (nameW).withWidth (roleW).reduced (3, 3));
    }

    void paint (juce::Graphics& g) override
    {
        using namespace RoutingPresets;
        const auto& t = Theme::p();
        g.fillAll (t.window);
        g.setFont (Theme::ui (13.0f, true));
        g.setColour (t.text);
        const char* summary = plan.mode == Mode::Gaming ? "Capture game audio. Keep the mic separate."
                            : plan.mode == Mode::Streaming ? "Capture mic, apps and callers."
                            : plan.mode == Mode::Podcast ? "Capture mic and callers only."
                            : "Send your mic to the call. Clear capture sends.";
        g.drawFittedText (summary, preset.getRight() + 10, 10, getWidth() - preset.getRight() - 22, 32,
                          juce::Justification::centredLeft, 2);
        g.setFont (Theme::ui (12.0f));
        g.setColour (t.textDim);
        g.drawText ("Strip", 12, 44, getWidth() / 5, 24, juce::Justification::centredLeft);
        g.drawText ("Role", 12 + (getWidth() - 24) / 5, 44, getWidth() / 5, 24, juce::Justification::centred);
        for (size_t i = 0; i < outputs.size(); ++i)
            g.drawText (headings[i], outputs[i].getBounds().translated (0, -26), juce::Justification::centred);
        for (const int s : inputs)
        {
            const auto area = roles[(size_t) s].getBounds();
            g.setColour (t.text);
            g.drawText (engine.getStripName (s), 12, area.getY(), area.getX() - 19, area.getHeight(),
                        juce::Justification::centredLeft, true);
            for (size_t i = 0; i < outputs.size(); ++i)
            {
                const auto action = plan.cell (engine, s, i);
                const bool on = action == Change::On;
                const bool change = (on || action == Change::Off) && engine.getStrip (s).busOn[plan.buses[i]].load() != on;
                auto rect = outputs[i].getBounds().withY (area.getY()).withHeight (area.getHeight());
                if (change)
                {
                    g.setColour (t.accent.withAlpha (0.15f));
                    g.fillRoundedRectangle (rect.toFloat(), 4.0f);
                }
                g.setColour (change ? t.accent : on ? t.text : t.textDim);
                const char* label = action == Change::Keep ? "Keep" : action == Change::Locked ? "Locked"
                                  : action == Change::Protected ? "Blocked" : on ? (change ? "+ On" : "On")
                                  : change ? "- Off" : "Off";
                g.drawText (label, rect, juce::Justification::centred);
            }
        }
        g.setColour (t.textDim);
        g.drawFittedText (message, status, juce::Justification::centredLeft, 2);
    }

private:
    RoutingPanel& owner;
    MixerEngine& engine;
    RoutingPresets::Plan plan;
    const char* headings[3] { "Listen", "Call", "Capture" };
    juce::ComboBox preset;
    std::array<juce::ComboBox, 3> outputs;
    std::array<juce::ComboBox, kNumStrips> roles;
    std::vector<int> inputs;
    juce::TextButton apply { "Apply sends" }, cancel { "Cancel" };
    juce::Rectangle<int> status;
    juce::String message;
};

void RoutingPanel::showPresets (bool show)
{
    if (show)
    {
        for (auto& cell : cells)
        {
            cell->key->setVisible (false);
            cell->knob->setVisible (false);
        }
        presets.setVisible (false);
        diagram.setVisible (false);
        editor = std::make_unique<PresetEditor> (*this);
        addAndMakeVisible (*editor);
        editor->setBounds (getLocalBounds());
    }
    else if (editor)
    {
        editor->setVisible (false);
        diagram.setVisible (true);
        resized();
        syncValues();
    }
    repaint();
}

RoutingPanel::RoutingPanel (MixerEngine& e) : engine (e)
{
    setTitle ("Routing matrix");
    diagram.onClick = [this] { showDiagram (! tracing); };
    source.setTitle ("Trace from strip or bus");
    source.onChange = [this] { repaint(); };
    presets.onClick = [this] { showPresets (true); };
    addAndMakeVisible (presets);
    addAndMakeVisible (diagram);
    addChildComponent (source);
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

static juce::String traceBusName (MixerEngine& engine, int bus)
{
    const auto id = engine.getBusId (bus);
    const auto name = engine.getBusName (bus);
    return id == name ? id : id + " / " + name;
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
    const int previous = source.getSelectedId();
    source.clear (juce::dontSendNotification);
    for (size_t i = 0; i < rows.size(); ++i)
        source.addItem (isStripRow (rows[i]) ? "Strip / " + rowNames[i]
                                              : "Bus / " + traceBusName (engine, rows[i] - kNumStrips), rows[i] + 1);
    if (! rows.empty())
        source.setSelectedId (source.indexOfItemId (previous) >= 0 ? previous : rows.front() + 1, juce::dontSendNotification);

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
                        if (e.getStrip (row).editLocked (ControlLocks::Routing) || ! e.getStrip (row).active.load() || ! e.getBus (bus).active.load()) return;
                        e.setRouteProtected (row, bus, ! e.getStrip (row).protects (bus));
                        safe->sync();
                        Session::save (e);
                    });
                };
            cell->key->onClick = [this, c]
            {
                if (! c->key->isEnabled()) { syncValues(); return; }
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
                if (! c->knob->isEnabled()) return;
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
        if (editor && editor->isVisible()) showPresets (false);
        rebuild();
        repaint();
        return;
    }

    if (editor && editor->isVisible()) { editor->update(); return; }
    if (tracing) repaint();
    else syncValues();
}

void RoutingPanel::syncValues()
{
    for (auto& c : cells)
    {
        const bool locked = isStripRow (c->row) ? engine.getStrip (c->row).editLocked (ControlLocks::Routing)
                                                : engine.getBus (c->row - kNumStrips).controls.has (ControlLocks::Routing);
        c->key->setEnabled (! locked);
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
        c->knob->setEnabled (! loops && ! locked);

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
    return juce::jmax (660, pad * 2 + nameWidth + (int) columns.size() * cellWidth);
}

int RoutingPanel::preferredHeight() const
{
    const int strips = (int) std::count_if (rows.begin(), rows.end(), [this] (int r) { return isStripRow (r); });
    const int gap = strips > 0 && strips < (int) rows.size() ? rowHeight / 2 : 0;
    return juce::jmax (360, 154 + (int) columns.size() * 62,
                       pad * 2 + headerHeight + (int) rows.size() * rowHeight + gap + 40);
}

void RoutingPanel::showDiagram (bool show, int row)
{
    tracing = show;
    if (row >= 0 && source.indexOfItemId (row + 1) >= 0)
        source.setSelectedId (row + 1, juce::dontSendNotification);
    diagram.setButtonText (show ? "Edit matrix" : "Trace routes");
    if (! show) syncValues();
    resized();
    repaint();
}

void RoutingPanel::resized()
{
    if (editor && editor->isVisible()) { editor->setBounds (getLocalBounds()); return; }
    presets.setVisible (! tracing);
    presets.setBounds (getWidth() - pad - 218, getHeight() - pad - 28, 96, 28);
    diagram.setBounds (getWidth() - pad - 116, getHeight() - pad - 28, 116, 28);
    source.setVisible (tracing);
    source.setBounds (pad, pad, juce::jmin (320, getWidth() - 2 * pad), 30);
    for (auto& c : cells)
    {
        c->key->setVisible (! tracing);
        c->knob->setVisible (! tracing);
    }
    if (tracing) return;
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
    if (tracing) { paintDiagram (g); return; }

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
    g.drawFittedText ("Right-click a send or press M to protect it. HELD means a bus feed would reach a protected bus.",
                      pad, getHeight() - pad - 28, getWidth() - pad * 2 - 226, 30, juce::Justification::topLeft, 2);
}

juce::Rectangle<int> RoutingPanel::busNode (int index) const
{
    const int h = juce::jmax (1, getHeight() - 128) / juce::jmax (1, (int) columns.size());
    const int w = getWidth() / 4;
    return juce::Rectangle<int> (getWidth() / 2 - w / 2, 74 + h * index, w, h).withSizeKeepingCentre (w, juce::jlimit (1, 62, h - 6));
}

int RoutingPanel::busAt (juce::Point<int> pos) const
{
    if (tracing)
        for (size_t i = 0; i < columns.size(); ++i)
            if (busNode ((int) i).contains (pos)) return columns[i];
    return -1;
}

void RoutingPanel::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (busAt (e.getPosition()) >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void RoutingPanel::mouseDown (const juce::MouseEvent& e)
{
    const int b = busAt (e.getPosition());
    if (b >= 0) showDiagram (true, kNumStrips + b);
}

void RoutingPanel::paintDiagram (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.setColour (t.textDim);
    g.setFont (Theme::ui (12.0f));
    g.drawFittedText ("Select a source or click a bus to follow its feeds. Tracing leaves routing unchanged.",
                      pad, getHeight() - pad - 28, getWidth() - pad * 2 - 124, 28, juce::Justification::centredLeft, 2);
    const int row = source.getSelectedId() - 1;
    if (row < 0) return;
    auto* strip = isStripRow (row) ? &engine.getStrip (row) : nullptr;
    auto* from = strip ? nullptr : &engine.getBus (row - kNumStrips);
    const int w = getWidth() * 29 / 100;
    const int cy = (getHeight() + 20) / 2;
    const auto origin = juce::Rectangle<int> (pad, cy - 56, w, 112);
    g.setFont (Theme::ui (11.0f, true));
    g.drawText (strip ? "INPUT" : "FROM BUS", pad, 52, w, 20, juce::Justification::centred);
    g.drawText ("BUS", 0, 52, getWidth(), 20, juce::Justification::centred);
    g.drawText ("OUTPUT", getWidth() - pad - w, 52, w, 20, juce::Justification::centred);

    const auto node = [&] (juce::Rectangle<int> r, const juce::String& title, const juce::String& sub, juce::Colour colour)
    {
        g.setColour (t.panel);
        g.fillRoundedRectangle (r.toFloat(), 6.0f);
        g.setColour (colour);
        g.drawRoundedRectangle (r.toFloat().reduced (0.7f), 6.0f, 1.4f);
        r.reduce (6, 2);
        g.setColour (t.text);
        g.setFont (Theme::ui (13.0f, true));
        g.drawFittedText (title, r.removeFromTop (r.getHeight() < 30 ? r.getHeight() : juce::jmin (26, r.getHeight() / 2)),
                          juce::Justification::centred, 1);
        g.setColour (t.textDim);
        g.setFont (Theme::ui (12.0f));
        if (! r.isEmpty()) g.drawFittedText (sub, r, juce::Justification::centred, juce::jmax (1, r.getHeight() / 13));
    };

    juce::StringArray inputs;
    if (strip)
    {
        switch ((SourceType) strip->sourceType.load())
        {
            case SourceType::None: inputs.add ("No input"); break;
            case SourceType::Device: inputs.add (strip->sourceDeviceName); break;
            case SourceType::Loopback: inputs.add (strip->loopbackName); break;
            case SourceType::Desktop: inputs.add ("Desktop audio"); break;
            case SourceType::AsioReturn: inputs.add ("ASIO return"); break;
            case SourceType::Main: inputs.add ("Main input " + juce::String (strip->inputChannel.load() + 1)); break;
            case SourceType::App:
                for (const auto& app : strip->getApps())
                    inputs.add (app->exe + (! app->capture() ? " (waiting)" : app->mute.load() ? " (muted)" : ""));
                break;
        }
    }
    else inputs.add ("Post-fader feeds");
    const bool muted = strip ? strip->mute.load() : from->mute.load();
    const bool fromDown = from && from->faderDb.load() + from->groupDb.load() <= -60.0f;
    if (muted) inputs.insert (0, "Muted");
    else if (fromDown) inputs.insert (0, "Bus down");
    node (origin, strip ? engine.getStripName (row) : traceBusName (engine, row - kNumStrips),
          inputs.joinIntoString ("\n"), muted ? t.mute : t.accent);

    auto* device = engine.getDeviceManager().getCurrentAudioDevice();
    const auto pairs = engine.getActiveOutputPairNames();
    const bool soloActive = engine.isSoloActive();
    for (size_t i = 0; i < columns.size(); ++i)
    {
        const int b = columns[i];
        auto& bus = engine.getBus (b);
        const bool self = &bus == from;
        const bool solo = strip && bus.monitor.load() && strip->solo.load();
        const bool enabled = strip ? strip->busOn[b].load() || solo : self || from->feedOn[(size_t) b].load();
        const int blocked = strip ? engine.blockedDestination (row, b) : -1;
        const auto db = strip ? strip->sendDb[b].load() : from->feedDb[(size_t) b].load();
        juce::String status;
        if (blocked >= 0) status = blocked == b ? "Protected" : "Held by " + engine.getBusName (blocked);
        else if (! enabled) status = "Send off";
        else if (strip && bus.monitor.load() && engine.isStripMutedBySolo (row)) status = "Excluded by solo";
        else if (from && ! self && soloActive && bus.monitor.load()) status = "Paused by solo";
        else if (muted || bus.mute.load()) status = "Muted";
        else if (fromDown) status = "Source down";
        else if (bus.faderDb.load() + bus.groupDb.load() <= -60.0f) status = "Bus down";
        else if (strip && ((bus.monitor.load() && strip->directMonitor.load())
                           || ! (solo ? engine.soloPreFader.load() : strip->sendPre[b].load()))
                 && strip->faderDb.load() + strip->groupDb.load() <= -60.0f) status = "Fader down";
        else if (! self && ! solo && db <= -60.0f) status = "Send down";
        const bool connected = status.isEmpty();
        if (connected) status = self ? juce::String ("Direct") : solo ? juce::String ("Solo") : levelText (db) + " dB";
        const auto colour = connected ? t.accent : (enabled || blocked >= 0) ? t.mute : t.line;
        const auto r = busNode ((int) i);
        const auto out = juce::Rectangle<int> (getWidth() - pad - w, r.getY(), w, r.getHeight());
        juce::String target, detail;
        auto outputColour = connected ? t.accent : t.line;
        switch ((BusTarget) bus.target.load())
        {
            case BusTarget::Off: target = "Output off"; outputColour = t.line; break;
            case BusTarget::Device:
                target = bus.deviceName;
                if (bus.sink && bus.sink->isHealthy()) detail = "Windows device";
                else
                {
                    detail = "Disconnected";
                    if (connected) outputColour = t.mute;
                }
                break;
            case BusTarget::MainPair:
            {
                const int altPair = engine.monitorAltPair.load();
                const bool alt = bus.monitor.load() && engine.monitorAlt.load() && altPair >= 0;
                const int pair = alt ? altPair : bus.outputPair.load();
                target = device ? device->getName() : juce::String ("Main device offline");
                if (device && device->isPlaying() && juce::isPositiveAndBelow (pair, pairs.size()))
                    detail = (alt ? "ALT / " : "") + pairs[pair];
                else
                {
                    detail = "Pair unavailable";
                    if (connected) outputColour = t.mute;
                }
                break;
            }
            case BusTarget::VirtualDriver: target = "OpenMix ASIO"; detail = "Virtual driver"; break;
        }
        g.setColour (colour);
        if (enabled)
        {
            juce::Path line;
            const float mid = 0.5f * (float) (origin.getRight() + r.getX());
            line.startNewSubPath ((float) origin.getRight(), (float) cy);
            line.cubicTo (mid, (float) cy, mid, (float) r.getCentreY(), (float) r.getX(), (float) r.getCentreY());
            g.strokePath (line, juce::PathStrokeType (2.0f));
        }
        g.setColour (outputColour);
        g.fillRect (r.getRight(), r.getCentreY() - 1, out.getX() - r.getRight(), 2);
        node (r, traceBusName (engine, b), status, colour);
        node (out, target, detail, outputColour);
    }
}
