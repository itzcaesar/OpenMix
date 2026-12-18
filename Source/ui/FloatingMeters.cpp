#include "ui/FloatingMeters.h"
#include "ui/Theme.h"
#include "ui/AnalyserPanel.h"
#include "app/AppSettings.h"

namespace
{
    constexpr int miniColW = 58, miniH = 150, bigColW = 112, bigH = 440, pad = 6;

    juce::String keyFor (FloatingMetersView::Kind k) { return k == FloatingMetersView::Kind::Mini ? "mini" : "meters"; }

    void drawMeter (juce::Graphics& g, juce::Rectangle<float> r, float db)
    {
        const auto& t = Theme::p();
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (r, 2.0f);
        const float frac = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
        if (frac <= 0.0f)
            return;
        g.setColour (db > -0.1f ? t.meterHigh : db > -12.0f ? t.meterMid : t.meterLow);
        g.fillRoundedRectangle (r.reduced (1.0f).withTrimmedTop ((r.getHeight() - 2.0f) * (1.0f - frac)), 1.5f);
    }
}

FloatingMetersView::FloatingMetersView (Kind k, MixerEngine& e, AnalysisFor a)
    : kind (k), engine (e), analysisFor (std::move (a))
{
    juce::StringArray ids;
    ids.addTokens (AppSettings::get().floatingValue (keyFor (kind) + "_channels"), ",", {});
    for (const auto& id : ids)
        if (id.containsOnly ("0123456789"))
            picked.push_back (id.getIntValue());
    const auto size = preferredSize();
    setSize (size.x, size.y);
    setTitle (kind == Kind::Mini ? "OpenMix mini" : "OpenMix meters");
    startTimerHz (30);
}

FloatingMetersView::~FloatingMetersView() = default;

std::vector<int> FloatingMetersView::channels() const
{
    std::vector<int> out;
    const bool mini = kind == Kind::Mini;
    auto isActive = [&] (int c) { return mini ? juce::isPositiveAndBelow (c, kNumStrips) && engine.getStrip (c).active.load()
                                              : juce::isPositiveAndBelow (c, kNumBuses) && engine.getBus (c).active.load(); };
    // Desk order, so the window reads like the desk.
    std::vector<int> order;
    if (mini)
        for (int s : engine.getStripDisplayOrder())
            order.push_back (s);
    else
        for (int b : engine.getBusDisplayOrder())
            order.push_back (b);
    for (int c : order)
        if (isActive (c) && (picked.empty() || std::find (picked.begin(), picked.end(), c) != picked.end()))
            out.push_back (c);
    if (out.empty() && ! picked.empty())   // every picked channel was removed: show them all again
        for (int c : order)
            if (isActive (c))
                out.push_back (c);
    return out;
}

void FloatingMetersView::setPicked (const std::vector<int>& p)
{
    picked = p;
    juce::StringArray ids;
    for (int c : picked)
        ids.add (juce::String (c));
    AppSettings::get().setFloatingValue (keyFor (kind) + "_channels", ids.joinIntoString (","));
    lastChannels.clear();
    timerCallback();
}

juce::Point<int> FloatingMetersView::preferredSize() const
{
    const int n = juce::jmax (1, (int) channels().size());
    return kind == Kind::Mini ? juce::Point<int> (n * miniColW + pad * 2, miniH)
                              : juce::Point<int> (n * bigColW + pad * 2, bigH);
}

juce::Rectangle<int> FloatingMetersView::muteArea (int column) const
{
    return { pad + column * miniColW + 4, getHeight() - pad - 22, miniColW - 8, 22 };
}

float FloatingMetersView::peakDb (int c) const
{
    const float lin = kind == Kind::Mini ? juce::jmax (engine.getStrip (c).peakL.load(), engine.getStrip (c).peakR.load())
                                         : juce::jmax (engine.getBus (c).peakL.load(), engine.getBus (c).peakR.load());
    return juce::Decibels::gainToDecibels (lin, -100.0f);
}

void FloatingMetersView::timerCallback()
{
    const auto ch = channels();
    if (ch != lastChannels || heldDb.size() != ch.size())
    {
        lastChannels = ch;
        drawn.assign (ch.size(), Column {});
        repaint();
        heldDb.assign (ch.size(), -100.0f);
        const auto size = preferredSize();
        if (auto* w = findParentComponentOfClass<juce::DocumentWindow>())
            w->setContentComponentSize (size.x, kind == Kind::Mini ? size.y : juce::jmax (size.y / 2, getHeight()));
    }
    const bool mini = kind == Kind::Mini;
    const int width = mini ? miniColW : bigColW;
    for (size_t i = 0; i < ch.size(); ++i)
    {
        const int c = ch[i];
        heldDb[i] = juce::jmax (peakDb (c), heldDb[i] - 0.8f);
        Column state;
        state.db = heldDb[i];
        state.name = mini ? engine.getStripName (c) : engine.getBusName (c);
        state.plate = mini ? Theme::tapeColour (engine.getStrip (c).colour) : Theme::busBarColour (c, engine.getBus (c).colour);
        if (mini)
        {
            state.muted = engine.getStrip (c).mute.load();
            state.locked = engine.getStrip (c).editLocked (ControlLocks::Mute);
        }
        else if (analysisFor)
            if (auto a = analysisFor (c))
            {
                const double st = a->loudness.shortTerm();
                state.loudness = std::isfinite (st) ? juce::roundToInt (st * 10) : -10000;
            }
        if (state != drawn[i])
        {
            drawn[i] = state;
            repaint (pad + (int) i * width, 0, width, getHeight());
        }
    }
}

void FloatingMetersView::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.window);
    const auto ch = channels();
    const bool mini = kind == Kind::Mini;
    const int colW = mini ? miniColW : bigColW;

    for (size_t i = 0; i < ch.size() && i < heldDb.size(); ++i)
    {
        const int c = ch[i];
        auto col = juce::Rectangle<int> (pad + (int) i * colW, pad, colW, getHeight() - pad * 2).reduced (4, 0);
        if (! g.clipRegionIntersects (col)) continue;
        const auto plate = mini ? Theme::tapeColour (engine.getStrip (c).colour) : Theme::busBarColour (c, engine.getBus (c).colour);
        const auto name = mini ? engine.getStripName (c) : engine.getBusName (c);

        // Name plate
        auto plateArea = col.removeFromTop (mini ? 18 : 24);
        g.setColour (plate);
        g.fillRoundedRectangle (plateArea.toFloat(), 3.0f);
        g.setColour (Theme::textOn (plate));
        g.setFont (Theme::ui (mini ? 10.0f : 12.0f, true));
        g.drawText (name, plateArea.reduced (4, 0), juce::Justification::centred, true);
        col.removeFromTop (4);

        const float db = heldDb[i];
        if (mini)
        {
            const auto muteR = muteArea ((int) i);
            col.setBottom (muteR.getY() - 4);
            drawMeter (g, col.withSizeKeepingCentre (14, col.getHeight()).toFloat(), db);

            const bool muted = engine.getStrip (c).mute.load();
            const bool locked = engine.getStrip (c).editLocked (ControlLocks::Mute);
            g.setColour (muted ? t.mute : t.raised);
            g.fillRoundedRectangle (muteR.toFloat(), 3.0f);
            g.setColour (muted ? t.onMute : (locked ? t.textFaint : t.textDim));
            g.setFont (Theme::ui (11.0f, true));
            g.drawText (locked ? "M (locked)" : "M", muteR, juce::Justification::centred, true);
        }
        else
        {
            // Peak and short-term loudness under a tall meter with a dB scale.
            auto numbers = col.removeFromBottom (44);
            col.removeFromBottom (6);
            auto scale = col.removeFromLeft (28);
            drawMeter (g, col.withSizeKeepingCentre (juce::jmin (44, col.getWidth()), col.getHeight()).toFloat(), db);
            g.setFont (Theme::mono (9.5f));
            g.setColour (t.textFaint);
            for (int mark : { 0, -6, -12, -24, -40, -60 })
            {
                const int y = col.getY() + (int) ((float) col.getHeight() * (float) -mark / 60.0f);
                g.drawText (juce::String (mark), scale.withY (y - 6).withHeight (12), juce::Justification::centredRight);
            }

            g.setFont (Theme::mono (15.0f));
            g.setColour (db > -0.1f ? t.meterHigh : t.text);
            g.drawText (db <= -99.0f ? juce::String ("-inf") : juce::String (db, 1), numbers.removeFromTop (22), juce::Justification::centred);
            double st = std::numeric_limits<double>::quiet_NaN();
            if (analysisFor)
                if (auto a = analysisFor (c))
                    st = a->loudness.shortTerm();
            g.setFont (Theme::mono (12.0f));
            g.setColour (t.textDim);
            g.drawText (std::isfinite (st) ? juce::String (st, 1) + " LUFS" : juce::String ("-- LUFS"), numbers, juce::Justification::centred);
        }
    }
}

void FloatingMetersView::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        showMenu();
        return;
    }
    if (kind != Kind::Mini)
        return;
    const auto ch = channels();
    for (size_t i = 0; i < ch.size(); ++i)
        if (muteArea ((int) i).contains (e.getPosition()))
        {
            auto& strip = engine.getStrip (ch[i]);
            if (strip.editLocked (ControlLocks::Mute))
                return;   // locked on the desk
            strip.mute.store (! strip.mute.load());
            engine.externalChanges.fetch_add (1);   // the desk shows it
            repaint();
            return;
        }
}

void FloatingMetersView::showMenu()
{
    juce::PopupMenu menu;
    const auto shown = channels();
    const bool mini = kind == Kind::Mini;
    menu.addSectionHeader (mini ? "Strips in this window" : "Buses in this window");
    const auto all = [&]
    {
        std::vector<int> v;
        if (mini) { for (int s : engine.getStripDisplayOrder()) if (engine.getStrip (s).active.load()) v.push_back (s); }
        else      { for (int b : engine.getBusDisplayOrder())   if (engine.getBus (b).active.load())   v.push_back (b); }
        return v;
    }();
    for (int c : all)
    {
        const bool on = std::find (shown.begin(), shown.end(), c) != shown.end();
        menu.addItem (mini ? engine.getStripName (c) : engine.getBusName (c), true, on, [this, c, shown, on]
        {
            auto next = shown;
            if (on) next.erase (std::remove (next.begin(), next.end(), c), next.end());
            else    next.push_back (c);
            setPicked (next);
        });
    }
    menu.addItem ("Show all", ! picked.empty(), false, [this] { setPicked ({}); });
    menu.addSeparator();
    if (auto* w = findParentComponentOfClass<juce::DocumentWindow>())
    {
        const bool top = w->isAlwaysOnTop();
        juce::Component::SafePointer<juce::DocumentWindow> safe (w);
        menu.addItem ("Always on top", true, top, [this, safe, top]
        {
            if (safe == nullptr)
                return;
            safe->setAlwaysOnTop (! top);
            AppSettings::get().setFloatingValue (keyFor (kind) + "_onTop", top ? "0" : "1");
        });
    }
    menu.showMenuAsync (juce::PopupMenu::Options());
}

//==============================================================================
FloatingMetersWindow::FloatingMetersWindow (FloatingMetersView::Kind k, MixerEngine& e, FloatingMetersView::AnalysisFor a)
    : juce::DocumentWindow (k == FloatingMetersView::Kind::Mini ? "OpenMix mini" : "OpenMix meters",
                            Theme::p().window, juce::DocumentWindow::closeButton),
      key (keyFor (k))
{
    // The desk's own dark title bar, like every other OpenMix window (not the white Windows one).
    setUsingNativeTitleBar (false);
    setTitleBarHeight (26);
    setTitleBarTextCentred (false);
    auto* view = new FloatingMetersView (k, e, std::move (a));
    setContentOwned (view, true);
    setResizable (k == FloatingMetersView::Kind::BigMeters, false);
    const auto state = AppSettings::get().floatingValue (key + "_state");
    if (state.isEmpty() || ! restoreWindowStateFromString (state))
        centreWithSize (getWidth(), getHeight());
    setAlwaysOnTop (AppSettings::get().floatingValue (key + "_onTop") != "0");
    setVisible (true);
    AppSettings::get().setFloatingValue (key + "_open", "1");
}

FloatingMetersWindow::~FloatingMetersWindow() = default;

void FloatingMetersWindow::saveState()
{
    if (isVisible() && key.isNotEmpty())
        AppSettings::get().setFloatingValue (key + "_state", getWindowStateAsString());
}

void FloatingMetersWindow::closeButtonPressed()
{
    AppSettings::get().setFloatingValue (key + "_open", "0");
    if (onClosed)
        onClosed();
}
