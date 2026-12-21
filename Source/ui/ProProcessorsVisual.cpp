#include "ui/ProProcessorsVisual.h"
#include "dsp/Biquad.h"
#include "dsp/Dynamics.h"
#include "engine/MixerEngine.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace
{
    float linX (float v, float x0, float w, float lo, float hi) noexcept
    {
        return x0 + std::clamp ((v - lo) / std::max (1.0e-4f, hi - lo), 0.0f, 1.0f) * w;
    }

    float xToLin (float x, float x0, float w, float lo, float hi) noexcept
    {
        return lo + std::clamp ((x - x0) / std::max (1.0f, w), 0.0f, 1.0f) * (hi - lo);
    }

    float linY (float v, float y0, float h, float lo, float hi) noexcept
    {
        return y0 + (1.0f - std::clamp ((v - lo) / std::max (1.0e-4f, hi - lo), 0.0f, 1.0f)) * h;
    }

    float yToLin (float y, float y0, float h, float lo, float hi) noexcept
    {
        return lo + std::clamp (1.0f - (y - y0) / std::max (1.0f, h), 0.0f, 1.0f) * (hi - lo);
    }

    float logFreqX (float hz, float x0, float w, float fMin, float fMax) noexcept
    {
        const float n = std::log (std::clamp (hz, fMin, fMax) / fMin) / std::log (fMax / fMin);
        return x0 + n * w;
    }

    float xToLogFreq (float x, float x0, float w, float fMin, float fMax) noexcept
    {
        const float n = std::clamp ((x - x0) / std::max (1.0f, w), 0.0f, 1.0f);
        return fMin * std::pow (fMax / fMin, n);
    }

    float evalBqDb (const Biquad& bq, double freqHz, double fs) noexcept
    {
        return omx::ParametricEq::evalBiquadDb (bq, freqHz, fs);
    }

    void drawRightVerticalMeter (juce::Graphics& g, juce::Rectangle<float> col,
                                 const juce::String& title, float levelDb, float minDb, float maxDb,
                                 juce::Colour barCol, bool fromTopDown, const juce::String& readoutStr)
    {
        const auto& t = Theme::p();
        g.setFont (Theme::ui (8.5f, true));
        g.setColour (t.textFaint);
        g.drawText (title, col.removeFromTop (11.0f), juce::Justification::centred);
        auto txt = col.removeFromBottom (12.0f);
        auto bar = col.reduced (std::max (4.0f, col.getWidth() * 0.25f), 3.0f);

        g.setColour (t.well);
        g.fillRoundedRectangle (bar, 2.0f);
        g.setColour (t.line);
        g.drawRoundedRectangle (bar.reduced (0.5f), 2.0f, 0.9f);

        const float frac = std::clamp ((levelDb - minDb) / std::max (0.1f, maxDb - minDb), 0.0f, 1.0f);
        const float fillH = bar.getHeight() * frac;
        if (fillH > 1.0f)
        {
            g.setColour (barCol.withAlpha (0.85f));
            if (fromTopDown)
                g.fillRoundedRectangle (bar.getX() + 1.0f, bar.getY() + 1.0f, bar.getWidth() - 2.0f, std::max (2.0f, fillH - 2.0f), 1.5f);
            else
                g.fillRoundedRectangle (bar.getX() + 1.0f, bar.getBottom() - fillH + 1.0f, bar.getWidth() - 2.0f, std::max (2.0f, fillH - 2.0f), 1.5f);
        }

        g.setFont (Theme::mono (9.5f));
        g.setColour (t.textDim);
        g.drawText (readoutStr, txt, juce::Justification::centred);
    }
}

//==============================================================================
// ProSuiteVisual base

ProSuiteVisual::ProSuiteVisual (ProcessingParams& p, std::function<void()> onEdit)
    : fx (p), notifyEdit (std::move (onEdit))
{
    setWantsKeyboardFocus (true);
    makeClickable (*this);
    startTimerHz (30);
}

ProSuiteVisual::~ProSuiteVisual()
{
    stopTimer();
}

void ProSuiteVisual::addPill (ParamPill p)  { pills.push_back (std::move (p)); }
void ProSuiteVisual::addChip (BarChip c)    { chips.push_back (std::move (c)); }

void ProSuiteVisual::notifyChanged()
{
    if (notifyEdit) notifyEdit();
    repaint();
}

void ProSuiteVisual::pushHistory (bool force)
{
    const auto cur = captureState();
    if (! force && ! undoStack.empty() && undoStack.back() == cur)
        return;
    undoStack.push_back (cur);
    if (undoStack.size() > 40)
        undoStack.erase (undoStack.begin());
    redoStack.clear();
}

void ProSuiteVisual::performUndo()
{
    if (undoStack.empty()) return;
    redoStack.push_back (captureState());
    const auto prev = undoStack.back();
    undoStack.pop_back();
    restoreState (prev);
    notifyChanged();
}

void ProSuiteVisual::performRedo()
{
    if (redoStack.empty()) return;
    undoStack.push_back (captureState());
    const auto next = redoStack.back();
    redoStack.pop_back();
    restoreState (next);
    notifyChanged();
}

void ProSuiteVisual::toggleAB()
{
    if (! snapInitialized)
    {
        snapA = snapB = captureState();
        snapInitialized = true;
    }
    if (activeSlotB) { snapB = captureState(); activeSlotB = false; pushHistory(); restoreState (snapA); }
    else             { snapA = captureState(); activeSlotB = true;  pushHistory(); restoreState (snapB); }
    notifyChanged();
}

void ProSuiteVisual::copyAB()
{
    if (! snapInitialized) { snapA = snapB = captureState(); snapInitialized = true; }
    if (activeSlotB) snapA = captureState();
    else             snapB = captureState();
    repaint();
}

void ProSuiteVisual::resized()
{
    auto r = getLocalBounds().toFloat();
    // With no mode chips the bar's left side would sit empty, so a pill or two goes there instead of in a row of its own.
    const bool pillsInBar = chips.empty() && ! pills.empty() && pills.size() <= 2;
    bottomBarRect = r.removeFromBottom (pillsInBar ? 38.0f : 32.0f);
    r.removeFromBottom (4.0f);

    if (! pills.empty() && ! pillsInBar)
    {
        pillRowRect = r.removeFromBottom (38.0f);
        r.removeFromBottom (4.0f);
    }
    else
    {
        pillRowRect = {};
    }

    auto frame = r;
    headerRect = frame.removeFromTop (24.0f).reduced (8.0f, 0.0f);
    plotRect = frame.reduced (8.0f, 6.0f);

    auto bb = bottomBarRect.reduced (4.0f, 4.0f);
    resetRect   = bb.removeFromRight (46.0f); bb.removeFromRight (4.0f);
    redoRect    = bb.removeFromRight (24.0f); bb.removeFromRight (3.0f);
    undoRect    = bb.removeFromRight (24.0f); bb.removeFromRight (5.0f);
    abCopyRect  = bb.removeFromRight (30.0f); bb.removeFromRight (3.0f);
    abRect      = bb.removeFromRight (42.0f); bb.removeFromRight (4.0f);
    presetRect  = bb.removeFromRight (68.0f); bb.removeFromRight (6.0f);
    if (pillsInBar)
        pillRowRect = bb.expanded (0.0f, 2.0f);

    if (! pills.empty())
    {
        auto pr = pillRowRect.reduced (4.0f, 2.0f);
        const float gap = 4.0f;
        const float w = (pr.getWidth() - gap * (float) (pills.size() - 1)) / (float) pills.size();
        for (size_t i = 0; i < pills.size(); ++i)
        {
            pills[i].bounds = pr.removeFromLeft (w);
            pr.removeFromLeft (gap);
        }
    }

    // Mode chips fill the bar's left side; the utilities (Factory, A/B, Copy, <, >, Reset) are on the right.
    for (auto& c : chips)
    {
        if (bb.getWidth() >= c.width)
        {
            c.bounds = bb.removeFromLeft (c.width);
            bb.removeFromLeft (4.0f);
        }
        else
        {
            c.bounds = {};
        }
    }
    layoutKeyboardControls();
}

namespace
{
    // Keep the drawn editor and its drag gestures. Native child controls supply
    // keyboard traversal, screen-reader roles, values and activation actions.
    struct EditorValue final : juce::Slider
    {
        std::function<void()> edit;
        void paint (juce::Graphics& g) override
        {
            if (hasKeyboardFocus (false)) Theme::drawFocusRing (g, getLocalBounds().toFloat(), 4.0f);
        }
        bool keyPressed (const juce::KeyPress& key) override
        {
            if (key == juce::KeyPress::returnKey) { edit(); return true; }
            return juce::Slider::keyPressed (key);
        }
    };

    struct EditorButton final : juce::TextButton
    {
        void paintButton (juce::Graphics& g, bool, bool) override
        {
            if (hasKeyboardFocus (false)) Theme::drawFocusRing (g, getLocalBounds().toFloat(), 4.0f);
        }
    };
}

void ProSuiteVisual::layoutKeyboardControls()
{
    for (size_t i = 0; i < pills.size(); ++i)
    {
        const auto& p = pills[i];
        if (i >= keyboardValues.size())
        {
            auto value = std::make_unique<EditorValue>();
            value->setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
            value->setRange (p.minVal, p.maxVal, p.step);
            value->setTitle (p.label);
            value->setDescription ("Use arrow keys to adjust or Enter to type a value.");
            value->setWantsKeyboardFocus (true);
            value->setInterceptsMouseClicks (false, false);
            value->setExplicitFocusOrder ((int) i + 1);
            value->edit = [this, i] { beginInlineEdit ((int) i); };
            value->textFromValueFunction = [this, i] (double v)
            {
                const auto& param = pills[i];
                return param.formatFn ? param.formatFn ((float) v) : juce::String (v * param.scale, 2);
            };
            value->onValueChange = [this, i]
            {
                auto& param = pills[i];
                if (! param.target || (param.enabledFn && ! param.enabledFn())) return;
                pushHistory();
                param.target->store ((float) keyboardValues[i]->getValue());
                notifyChanged();
            };
            addAndMakeVisible (*value);
            keyboardValues.push_back (std::move (value));
        }
        keyboardValues[i]->setBounds (p.bounds.toNearestInt());
    }
    const juce::Rectangle<float> tools[] { presetRect, abRect, abCopyRect, undoRect, redoRect, resetRect };
    const char* names[] { "Factory presets", "Compare A and B", "Copy to other slot", "Undo", "Redo", "Reset" };
    for (size_t i = 0; i < chips.size() + 6; ++i)
    {
        const bool isChip = i < chips.size();
        const int tool = (int) i - (int) chips.size();
        if (i >= keyboardButtons.size())
        {
            auto button = std::make_unique<EditorButton>();
            button->setTitle (isChip ? chips[i].id : juce::String (names[tool]));
            button->setWantsKeyboardFocus (true);
            button->setExplicitFocusOrder ((int) (pills.size() + i + 1));
            button->setInterceptsMouseClicks (false, false);
            button->onClick = [this, i, tool]
            {
                if (tool >= 0) activateUtility (tool);
                else if (chips[i].onClick) chips[i].onClick (localAreaToGlobal (chips[i].bounds.toNearestInt()));
            };
            addAndMakeVisible (*button);
            keyboardButtons.push_back (std::move (button));
        }
        const auto bounds = (isChip ? chips[i].bounds : tools[tool]).toNearestInt();
        keyboardButtons[i]->setBounds (bounds);
        keyboardButtons[i]->setVisible (! bounds.isEmpty());
    }
    syncKeyboardControls();
}

void ProSuiteVisual::syncKeyboardControls()
{
    for (size_t i = 0; i < keyboardValues.size(); ++i)
    {
        const auto& p = pills[i];
        if (p.target) keyboardValues[i]->setValue (p.target->load(), juce::dontSendNotification);
        keyboardValues[i]->setEnabled (p.target && (! p.enabledFn || p.enabledFn()));
    }
    if (keyboardButtons.empty()) return;
    for (size_t i = 0; i < chips.size(); ++i)
        if (chips[i].textFn) keyboardButtons[i]->setTitle (chips[i].textFn());
    keyboardButtons[chips.size() + 3]->setEnabled (! undoStack.empty());
    keyboardButtons[chips.size() + 4]->setEnabled (! redoStack.empty());
}

void ProSuiteVisual::timerCallback()
{
    if (! snapInitialized)
    {
        snapA = snapB = captureState();
        snapInitialized = true;
    }
    tickTelemetry();
    syncKeyboardControls();
    repaint();
}

int ProSuiteVisual::hitTestPill (juce::Point<float> pt) const noexcept
{
    for (int i = 0; i < (int) pills.size(); ++i)
        if (pills[(size_t) i].bounds.contains (pt))
            return i;
    return -1;
}

int ProSuiteVisual::hitTestChip (juce::Point<float> pt) const noexcept
{
    for (int i = 0; i < (int) chips.size(); ++i)
        if (! chips[(size_t) i].bounds.isEmpty() && chips[(size_t) i].bounds.contains (pt))
            return i;
    return -1;
}

void ProSuiteVisual::mouseMove (const juce::MouseEvent& e)
{
    const int hp = hitTestPill (e.position);
    const int hc = hitTestChip (e.position);
    int hu = -1;
    if      (presetRect.contains (e.position)) hu = 0;
    else if (abRect.contains (e.position))     hu = 1;
    else if (abCopyRect.contains (e.position)) hu = 2;
    else if (undoRect.contains (e.position))   hu = 3;
    else if (redoRect.contains (e.position))   hu = 4;
    else if (resetRect.contains (e.position))  hu = 5;

    const bool plotChanged = handlePlotMouseMove (e);
    if (hp != hoveredPill || hc != hoveredChip || hu != hoveredUtil || plotChanged)
    {
        hoveredPill = hp;
        hoveredChip = hc;
        hoveredUtil = hu;
        setMouseCursor ((hp >= 0 || hc >= 0 || hu >= 0) ? juce::MouseCursor::PointingHandCursor
                                                        : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void ProSuiteVisual::mouseExit (const juce::MouseEvent&)
{
    hoveredPill = hoveredChip = hoveredUtil = -1;
    setMouseCursor (juce::MouseCursor::NormalCursor);
    repaint();
}

void ProSuiteVisual::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    commitInlineEdit();

    const int pi = hitTestPill (e.position);
    if (pi >= 0)
    {
        const auto& p = pills[(size_t) pi];
        if (p.target == nullptr || (p.enabledFn && ! p.enabledFn()))
            return;
        if (e.mods.isPopupMenu())
        {
            beginInlineEdit (pi);
            return;
        }
        draggingPill = pi;
        dragStartVal = p.target->load();
        dragStartPos = e.position;
        dragPushedUndo = false;
        return;
    }

    const int ci = hitTestChip (e.position);
    if (ci >= 0)
    {
        auto& c = chips[(size_t) ci];
        if (c.onClick)
            c.onClick (localAreaToGlobal (c.bounds.toNearestInt()));
        return;
    }

    const juce::Rectangle<float> tools[] { presetRect, abRect, abCopyRect, undoRect, redoRect, resetRect };
    for (int i = 0; i < 6; ++i)
        if (tools[i].contains (e.position)) { activateUtility (i); return; }

    if (! e.mods.isPopupMenu() && plotRect.contains (e.position) && handlePlotMouseDown (e))
    {
        draggingPlot = true;
        repaint();
    }
}

void ProSuiteVisual::activateUtility (int index)
{
    if (index == 0)
    {
        juce::PopupMenu m;
        buildPresetsMenu (m);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (presetRect.toNearestInt())),
            [safe = juce::Component::SafePointer<ProSuiteVisual> (this)] (int id)
            {
                if (safe != nullptr && id > 0)
                {
                    safe->pushHistory();
                    safe->applyPresetId (id);
                    safe->notifyChanged();
                }
            });
        return;
    }
    if (index == 1)     { toggleAB(); return; }
    if (index == 2) { copyAB(); return; }
    if (index == 3)   { performUndo(); return; }
    if (index == 4)   { performRedo(); return; }
    if (index == 5)
    {
        pushHistory();
        resetToDefaults();
        notifyChanged();
        return;
    }
}

void ProSuiteVisual::mouseDrag (const juce::MouseEvent& e)
{
    if (draggingPill >= 0 && draggingPill < (int) pills.size())
    {
        auto& p = pills[(size_t) draggingPill];
        if (p.target == nullptr) return;
        if (! dragPushedUndo) { pushHistory(); dragPushedUndo = true; }

        const float dy = (dragStartPos.y - e.position.y) * (e.mods.isShiftDown() ? 0.2f : 1.0f);
        const float span = p.maxVal - p.minVal;
        float nextVal = p.logDrag
            ? dragStartVal * std::pow (std::max (2.0f, p.maxVal / std::max (0.1f, p.minVal)), dy / 140.0f)
            : dragStartVal + dy * (span / 140.0f);
        if (p.step > 0.0f)
            nextVal = std::round (nextVal / p.step) * p.step;
        p.target->store (std::clamp (nextVal, p.minVal, p.maxVal));
        notifyChanged();
        return;
    }

    if (draggingPlot)
    {
        if (! dragPushedUndo) { pushHistory(); dragPushedUndo = true; }
        handlePlotMouseDrag (e);
        notifyChanged();
    }
}

void ProSuiteVisual::mouseUp (const juce::MouseEvent& e)
{
    if (draggingPlot)
        handlePlotMouseUp (e);
    draggingPill = -1;
    draggingPlot = false;
    dragPushedUndo = false;
    repaint();
}

void ProSuiteVisual::mouseDoubleClick (const juce::MouseEvent& e)
{
    const int pi = hitTestPill (e.position);
    if (pi >= 0)
    {
        beginInlineEdit (pi);
        return;
    }
    if (plotRect.contains (e.position) && handlePlotDoubleClick (e))
        notifyChanged();
}

void ProSuiteVisual::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (wheel.deltaY == 0.0f) return;
    const int pi = hitTestPill (e.position);
    if (pi < 0 || pi >= (int) pills.size()) return;
    const auto& p = pills[(size_t) pi];
    if (p.target == nullptr || (p.enabledFn && ! p.enabledFn())) return;

    pushHistory();
    const float mult = e.mods.isShiftDown() ? 0.25f : 1.0f;
    float v = p.target->load();
    if (p.logDrag)
        v *= std::pow (e.mods.isShiftDown() ? 1.02f : 1.08f, wheel.deltaY * 4.0f);
    else
        v += (wheel.deltaY > 0.0f ? 1.0f : -1.0f) * std::max (p.step, (p.maxVal - p.minVal) * 0.025f) * mult;
    if (p.step > 0.0f)
        v = std::round (v / p.step) * p.step;
    p.target->store (std::clamp (v, p.minVal, p.maxVal));
    notifyChanged();
}

bool ProSuiteVisual::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress ('z', juce::ModifierKeys::ctrlModifier, 0)) { performUndo(); return true; }
    if (key == juce::KeyPress ('y', juce::ModifierKeys::ctrlModifier, 0)) { performRedo(); return true; }
    return false;
}

void ProSuiteVisual::beginInlineEdit (int pillIndex)
{
    const auto& p = pills[(size_t) pillIndex];
    if (p.target == nullptr || (p.enabledFn && ! p.enabledFn())) return;
    inlineEditPill = pillIndex;
    inlineEditor = std::make_unique<juce::TextEditor>();
    inlineEditor->setFont (Theme::mono (11.5f));
    inlineEditor->setJustification (juce::Justification::centred);
    inlineEditor->setText (juce::String (p.target->load() * p.scale, std::abs (p.scale) > 2.0f ? 0 : 1), false);
    inlineEditor->selectAll();
    inlineEditor->setBounds (p.bounds.toNearestInt());
    inlineEditor->onReturnKey = [safe = juce::Component::SafePointer<ProSuiteVisual> (this)] { if (safe) safe->commitInlineEdit(); };
    inlineEditor->onEscapeKey = [safe = juce::Component::SafePointer<ProSuiteVisual> (this)] { if (safe) safe->cancelInlineEdit(); };
    inlineEditor->onFocusLost = [safe = juce::Component::SafePointer<ProSuiteVisual> (this)] { if (safe) safe->commitInlineEdit(); };
    addAndMakeVisible (*inlineEditor);
    inlineEditor->grabKeyboardFocus();
}

void ProSuiteVisual::commitInlineEdit()
{
    if (inlineEditor == nullptr) return;
    const auto txt = inlineEditor->getText().trim();
    const int pi = inlineEditPill;
    inlineEditor.reset();
    inlineEditPill = -1;
    if (txt.isEmpty() || pi < 0 || pi >= (int) pills.size()) return;
    const auto& p = pills[(size_t) pi];
    if (p.target == nullptr) return;

    double v = txt.getDoubleValue();
    if (txt.containsIgnoreCase ("k")) v *= 1000.0;
    v /= (double) p.scale;

    pushHistory();
    p.target->store (std::clamp ((float) v, p.minVal, p.maxVal));
    notifyChanged();
}

void ProSuiteVisual::cancelInlineEdit()
{
    inlineEditor.reset();
    inlineEditPill = -1;
}

void ProSuiteVisual::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const float frameBottom = juce::jmin (pillRowRect.isEmpty() ? bottomBarRect.getY() : pillRowRect.getY(), bottomBarRect.getY()) - 4.0f;
    const auto frame = getLocalBounds().toFloat().withBottom (frameBottom);
    {
        const Theme::ScopedDarkPalette dark;
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (frame, Theme::controlRadius);
        g.setColour (t.line);
        g.drawRoundedRectangle (frame.reduced (0.5f), Theme::controlRadius, 1.0f);

        drawOverviewItems (g, headerRect);
        g.setColour (t.line);
        g.fillRect (frame.getX() + 1.0f, headerRect.getBottom() + 1.0f, frame.getWidth() - 2.0f, 1.0f);

        if (plotRect.getWidth() >= 40.0f && plotRect.getHeight() >= 40.0f)
            paintPlot (g, plotRect);
    }

    // Bottom bar background first: pills may sit inside it
    g.setColour (t.well.withAlpha (0.65f));
    g.fillRoundedRectangle (bottomBarRect, 5.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (bottomBarRect.reduced (0.5f), 5.0f, 1.0f);

    // Parameter pill row
    if (! pills.empty())
    {
        for (int i = 0; i < (int) pills.size(); ++i)
        {
            const auto& p = pills[(size_t) i];
            const bool en = ! p.enabledFn || p.enabledFn();
            const bool hot = (hoveredPill == i || draggingPill == i) && en;
            g.setColour (hot ? t.raised : t.panel.withAlpha (en ? 0.92f : 0.45f));
            g.fillRoundedRectangle (p.bounds, 5.0f);
            g.setColour (draggingPill == i ? t.accent : t.line.withAlpha (en ? 0.9f : 0.4f));
            g.drawRoundedRectangle (p.bounds.reduced (0.5f), 5.0f, draggingPill == i ? 1.2f : 1.0f);

            auto area = p.bounds.reduced (4.0f, 2.0f);
            g.setFont (Theme::ui (8.5f, true));
            g.setColour (t.textFaint);
            g.drawText (p.label, area.removeFromTop (12.0f), juce::Justification::centred, true);

            const float rawVal = p.target != nullptr ? p.target->load() : p.defaultVal;
            const juce::String valStr = p.formatFn
                ? p.formatFn (rawVal)
                : juce::String (rawVal * p.scale, std::abs (p.scale) > 2.0f ? 0 : 1);
            g.setFont (Theme::mono (10.5f));
            g.setColour (en ? (draggingPill == i ? t.accent : t.text) : t.textFaint);
            g.drawText (valStr, area, juce::Justification::centred, true);
        }
    }

    auto drawBtn = [&] (juce::Rectangle<float> r, const juce::String& label, bool active, bool hot, bool enabled = true)
    {
        if (r.isEmpty()) return;
        g.setColour (! enabled ? t.well.withAlpha (0.35f)
                    : active   ? t.accent.withAlpha (t.dark ? 0.20f : 0.38f)
                    : hot      ? t.raised
                               : t.raised.withAlpha (0.45f));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (active ? t.accent : t.line);
        g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 0.9f);
        g.setFont (Theme::ui (9.8f, active));
        g.setColour (! enabled ? t.textFaint : (active ? (t.dark ? t.accent : t.text) : t.textDim));
        g.drawText (label, r, juce::Justification::centred, true);
    };

    for (int i = 0; i < (int) chips.size(); ++i)
    {
        const auto& c = chips[(size_t) i];
        drawBtn (c.bounds, c.textFn ? c.textFn() : c.id, c.activeFn && c.activeFn(), hoveredChip == i);
    }

    drawBtn (presetRect, "Factory", false, hoveredUtil == 0);   // built-in; the header's Presets holds saved ones
    drawBtn (abRect,     activeSlotB ? "A / [B]" : "[A] / B", true, hoveredUtil == 1);
    drawBtn (abCopyRect, activeSlotB ? "B>A" : "A>B", false, hoveredUtil == 2);
    drawBtn (undoRect,   "<", false, hoveredUtil == 3, ! undoStack.empty());
    drawBtn (redoRect,   ">", false, hoveredUtil == 4, ! redoStack.empty());
    drawBtn (resetRect,  "Reset", false, hoveredUtil == 5);
}

juce::String ProSuiteVisual::getTooltip()
{
    const auto p = getMouseXYRelative().toFloat();
    if (presetRect.contains (p)) return "Built-in starting points. Your own saved presets are under Presets at the top.";
    if (abRect.contains (p))     return "Keep two versions of these settings, A and B, and switch between them to compare.";
    if (abCopyRect.contains (p)) return "Copy the version you're on over the other one.";
    if (undoRect.contains (p))   return "Undo";
    if (redoRect.contains (p))   return "Redo";
    if (resetRect.contains (p))  return "Back to the default settings.";
    return juce::SettableTooltipClient::getTooltip();
}

void ProSuiteVisual::drawMetricChips (juce::Graphics& g, juce::Rectangle<float> header,
                                      std::initializer_list<std::tuple<juce::String, juce::String, bool>> items,
                                      bool moduleActive)
{
    const auto& t = Theme::p();
    const auto badgeRect = header.removeFromRight (52.0f).withSizeKeepingCentre (48.0f, 15.0f);
    g.setColour (moduleActive ? t.accent.withAlpha (0.18f) : t.raised.withAlpha (0.7f));
    g.fillRoundedRectangle (badgeRect, 3.0f);
    g.setColour (moduleActive ? t.accent : t.textFaint);
    g.setFont (Theme::ui (9.0f, true));
    g.drawText (moduleActive ? "ACTIVE" : "BYPASS", badgeRect, juce::Justification::centred);

    const int n = (int) items.size();
    if (n <= 0 || header.getWidth() < 40.0f) return;
    const float cellW = header.getWidth() / (float) n;
    for (const auto& [lbl, val, hi] : items)
    {
        auto cell = header.removeFromLeft (cellW);
        const float lw = std::min (cell.getWidth() * 0.45f,
                                   (float) juce::GlyphArrangement::getStringWidthInt (Theme::ui (9.0f, true), lbl) + 5.0f);
        g.setFont (Theme::ui (9.0f, true));
        g.setColour (t.textFaint);
        g.drawText (lbl, cell.removeFromLeft (lw), juce::Justification::centredLeft, true);
        g.setFont (Theme::mono (10.0f));
        g.setColour (! moduleActive ? t.textFaint : (hi ? t.accent : t.text));
        g.drawText (val, cell, juce::Justification::centredLeft, true);
    }
}

void ProSuiteVisual::drawScrollingTrace (juce::Graphics& g, juce::Rectangle<float> area,
                                          const std::array<float, 140>& traceA, const std::array<float, 140>& traceB,
                                          int head, float minDb, float maxDb,
                                          juce::Colour colA, juce::Colour colB, bool drawBAsReductionDown)
{
    constexpr int N = 140;
    juce::Path pathA, fillA, pathB, fillB;
    for (int i = 0; i < N; ++i)
    {
        const int idx = (head + i) % N;
        const float x = area.getX() + ((float) i / (float) (N - 1)) * area.getWidth();
        const float yA = linY (std::clamp (traceA[(size_t) idx], minDb, maxDb), area.getY(), area.getHeight(), minDb, maxDb);

        float yB = area.getY();
        if (drawBAsReductionDown)
        {
            const float span = std::max (1.0f, maxDb - minDb);
            const float redNorm = std::clamp (traceB[(size_t) idx] / 24.0f, 0.0f, 1.0f);
            yB = area.getY() + redNorm * (area.getHeight() * (span > 0 ? 0.72f : 0.7f));
        }
        else
        {
            yB = linY (std::clamp (traceB[(size_t) idx], minDb, maxDb), area.getY(), area.getHeight(), minDb, maxDb);
        }

        if (i == 0)
        {
            fillA.startNewSubPath (x, area.getBottom());
            fillA.lineTo (x, yA);
            pathA.startNewSubPath (x, yA);

            fillB.startNewSubPath (x, drawBAsReductionDown ? area.getY() : area.getBottom());
            fillB.lineTo (x, yB);
            pathB.startNewSubPath (x, yB);
        }
        else
        {
            fillA.lineTo (x, yA);
            pathA.lineTo (x, yA);
            fillB.lineTo (x, yB);
            pathB.lineTo (x, yB);
        }
    }
    fillA.lineTo (area.getRight(), area.getBottom());
    fillA.closeSubPath();
    fillB.lineTo (area.getRight(), drawBAsReductionDown ? area.getY() : area.getBottom());
    fillB.closeSubPath();

    g.setColour (colA.withAlpha (0.16f));
    g.fillPath (fillA);
    g.setColour (colA.withAlpha (0.65f));
    g.strokePath (pathA, juce::PathStrokeType (1.3f));

    g.setColour (colB.withAlpha (0.24f));
    g.fillPath (fillB);
    g.setColour (colB);
    g.strokePath (pathB, juce::PathStrokeType (1.6f));
}

void ProSuiteVisual::drawNodeDot (juce::Graphics& g, juce::Point<float> pt, const juce::String& tag,
                                  juce::Colour col, bool active, bool hovered, bool dragging)
{
    const auto& t = Theme::p();
    const auto c = active ? col : t.textFaint;
    if (hovered || dragging)
    {
        g.setColour (c.withAlpha (0.28f));
        g.fillEllipse (pt.x - 11.0f, pt.y - 11.0f, 22.0f, 22.0f);
    }
    const float r = dragging ? 7.5f : (hovered ? 7.0f : 6.0f);
    g.setColour (c);
    g.fillEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
    g.setColour (hovered ? juce::Colours::white : c.brighter (0.25f));
    g.drawEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f, 1.3f);
    g.setFont (Theme::ui (8.5f, true));
    g.setColour (active ? juce::Colour (0xff121216) : t.textDim);
    g.drawText (tag, juce::Rectangle<float> (pt.x - 8.0f, pt.y - 6.0f, 16.0f, 12.0f), juce::Justification::centred);
}

void ProSuiteVisual::drawTagPill (juce::Graphics& g, juce::Rectangle<float> bounds, juce::Point<float> anchor,
                                  const juce::String& text)
{
    const auto& t = Theme::p();
    const auto font = Theme::mono (10.0f);
    const float w = (float) juce::GlyphArrangement::getStringWidthInt (font, text) + 12.0f;
    float x = std::clamp (anchor.x - w * 0.5f, bounds.getX() + 4.0f, bounds.getRight() - w - 4.0f);
    float y = anchor.y - 30.0f;
    if (y < bounds.getY() + 4.0f) y = anchor.y + 16.0f;
    const juce::Rectangle<float> r (x, y, w, 19.0f);
    g.setColour (t.panel.withAlpha (0.94f));
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (t.accent);
    g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);
    g.setFont (font);
    g.setColour (t.text);
    g.drawText (text, r, juce::Justification::centred);
}

juce::String ProSuiteVisual::fmtSigned (float v, int dec)
{
    if (std::abs (v) < 0.05f) return "0.0";
    return (v > 0.0f ? "+" : "") + juce::String (v, dec);
}

//==============================================================================
// ProCompVisual (Pro-C 2 style)

ProCompVisual::ProCompVisual (ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
    : ProSuiteVisual (p, std::move (onEdit)), getGrDb (std::move (grFn))
{
    inHist.fill (-60.0f);
    grHist.fill (0.0f);
    setTooltip ("Drag T (threshold) and R (ratio) on the curve, or pick a style. Drag a pill below to change its value.");

    addPill ({ "THRESH", &fx.compThresholdDb, -60.0f, 0.0f, 0.5f, -18.0f, 1.0f, false,
               [] (float v) { return juce::String (v, 1) + " dB"; }, {} });
    addPill ({ "RATIO", &fx.compRatio, 1.0f, 20.0f, 0.1f, 3.0f, 1.0f, true,
               [] (float v) { return juce::String (v, 1) + ":1"; }, {} });
    addPill ({ "KNEE", &fx.compKneeDb, 0.0f, 18.0f, 0.5f, 6.0f, 1.0f, false,
               [] (float v) { return juce::String (v, 1) + " dB"; }, {} });
    addPill ({ "ATTACK", &fx.compAttackMs, 0.1f, 100.0f, 0.1f, 5.0f, 1.0f, true,
               [] (float v) { return juce::String (v, v >= 10.0f ? 0 : 1) + " ms"; }, {} });
    addPill ({ "RELEASE", &fx.compReleaseMs, 10.0f, 1000.0f, 1.0f, 120.0f, 1.0f, true,
               [] (float v) { return juce::String (juce::roundToInt (v)) + " ms"; }, {} });
    addPill ({ "MAKEUP", &fx.compMakeupDb, -12.0f, 18.0f, 0.1f, 0.0f, 1.0f, false,
               [this] (float v)
               {
                   if (fx.compAutoMakeup.load())
                   {
                       omx::Compressor c;
                       c.thresholdDb = fx.compThresholdDb.load();
                       c.ratio = fx.compRatio.load();
                       c.autoMakeup = true;
                       return "A " + fmtSigned (c.makeupDb()) + " dB";
                   }
                   return fmtSigned (v) + " dB";
               },
               [this] { return ! fx.compAutoMakeup.load(); } });
    addPill ({ "SC HPF", &fx.compScHpfHz, 20.0f, 300.0f, 1.0f, 20.0f, 1.0f, true,
               [] (float v) { return v <= 25.0f ? juce::String ("Off") : juce::String (juce::roundToInt (v)) + " Hz"; }, {} });
    addPill ({ "LOOK", &fx.compLookaheadMs, 0.0f, 10.0f, 0.1f, 0.0f, 1.0f, false,
               [] (float v) { return v < 0.05f ? juce::String ("0 ms") : juce::String (v, 1) + " ms"; }, {} });
    addPill ({ "MIX", &fx.compMix, 0.0f, 2.0f, 0.01f, 1.0f, 100.0f, false,
               [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }, {} });

    addChip ({ "Style",
               [this] { return juce::String ("Style: ") + styleName (fx.compStyle.load()); },
               [this] { return fx.compStyle.load() != 0; },
               [this] (juce::Rectangle<int> area)
               {
                   juce::PopupMenu m;
                   const int cur = fx.compStyle.load();
                   for (int s = 0; s <= (int) omx::Compressor::Style::TTM; ++s)
                   {
                       const juce::String label = (s == (int) omx::Compressor::Style::TTM)
                           ? "TTM (To The Max)" : styleName (s);
                       m.addItem (s + 1, label, true, s == cur);
                   }
                   m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (area),
                       [safe = juce::Component::SafePointer<ProCompVisual> (this)] (int id)
                       {
                           if (safe && id > 0) { safe->pushHistory(); safe->fx.compStyle.store (id - 1); safe->notifyChanged(); }
                       });
               }, 96.0f });

    addChip ({ "AutoGain",
               [] { return "Auto Gain"; },
               [this] { return fx.compAutoMakeup.load(); },
               [this] (juce::Rectangle<int>)
               {
                   pushHistory();
                   fx.compAutoMakeup.store (! fx.compAutoMakeup.load());
                   notifyChanged();
               }, 74.0f });
}

const char* ProCompVisual::styleName (int st) noexcept
{
    static constexpr const char* kNames[6] { "Clean", "Classic", "Vocal", "Opto", "Punch", "TTM" };
    return kNames[std::clamp (st, 0, 5)];
}

ProSuiteVisual::Snapshot ProCompVisual::captureState() const
{
    return {
        fx.compThresholdDb.load(), fx.compRatio.load(), fx.compKneeDb.load(),
        fx.compAttackMs.load(), fx.compReleaseMs.load(), (float) fx.compStyle.load(),
        fx.compAutoMakeup.load() ? 1.0f : 0.0f, fx.compMakeupDb.load(),
        fx.compMix.load(), fx.compScHpfHz.load(), fx.compLookaheadMs.load()
    };
}

void ProCompVisual::restoreState (const Snapshot& s)
{
    if (s.size() < 11) return;
    fx.compThresholdDb.store (s[0]); fx.compRatio.store (s[1]); fx.compKneeDb.store (s[2]);
    fx.compAttackMs.store (s[3]); fx.compReleaseMs.store (s[4]); fx.compStyle.store ((int) s[5]);
    fx.compAutoMakeup.store (s[6] > 0.5f); fx.compMakeupDb.store (s[7]);
    fx.compMix.store (s[8]); fx.compScHpfHz.store (s[9]); fx.compLookaheadMs.store (s[10]);
}

void ProCompVisual::buildPresetsMenu (juce::PopupMenu& m)
{
    m.addItem (1, "Default Clean");
    m.addSeparator();
    m.addItem (2, "Vocal Smooth Leveler");
    m.addItem (3, "Broadcast Speech Tight");
    m.addItem (4, "Warm Optical Glue");
    m.addItem (5, "NY Parallel Punch");
    m.addItem (6, "To The Max (TTM Multiband)");
}

void ProCompVisual::applyPresetId (int id)
{
    switch (id)
    {
        case 1: resetToDefaults(); break;
        case 2:
            fx.compStyle.store ((int) omx::Compressor::Style::Vocal);
            fx.compThresholdDb.store (-20.0f); fx.compRatio.store (3.2f); fx.compKneeDb.store (8.0f);
            fx.compAttackMs.store (3.0f); fx.compReleaseMs.store (110.0f);
            fx.compScHpfHz.store (90.0f); fx.compLookaheadMs.store (2.0f); fx.compMix.store (1.0f);
            fx.compAutoMakeup.store (true);
            break;
        case 3:
            fx.compStyle.store ((int) omx::Compressor::Style::Clean);
            fx.compThresholdDb.store (-16.0f); fx.compRatio.store (4.5f); fx.compKneeDb.store (4.0f);
            fx.compAttackMs.store (1.5f); fx.compReleaseMs.store (80.0f);
            fx.compScHpfHz.store (110.0f); fx.compLookaheadMs.store (3.0f); fx.compMix.store (1.0f);
            fx.compAutoMakeup.store (true);
            break;
        case 4:
            fx.compStyle.store ((int) omx::Compressor::Style::Opto);
            fx.compThresholdDb.store (-22.0f); fx.compRatio.store (2.5f); fx.compKneeDb.store (12.0f);
            fx.compAttackMs.store (12.0f); fx.compReleaseMs.store (220.0f);
            fx.compScHpfHz.store (60.0f); fx.compLookaheadMs.store (0.0f); fx.compMix.store (1.0f);
            fx.compAutoMakeup.store (true);
            break;
        case 5:
            fx.compStyle.store ((int) omx::Compressor::Style::Punch);
            fx.compThresholdDb.store (-26.0f); fx.compRatio.store (6.5f); fx.compKneeDb.store (3.0f);
            fx.compAttackMs.store (8.0f); fx.compReleaseMs.store (95.0f);
            fx.compScHpfHz.store (80.0f); fx.compLookaheadMs.store (1.5f); fx.compMix.store (0.45f);
            fx.compAutoMakeup.store (true);
            break;
        case 6:
            fx.compStyle.store ((int) omx::Compressor::Style::TTM);
            fx.compThresholdDb.store (-20.0f); fx.compRatio.store (4.0f); fx.compKneeDb.store (6.0f);
            fx.compAttackMs.store (4.0f); fx.compReleaseMs.store (110.0f);
            fx.compScHpfHz.store (20.0f); fx.compLookaheadMs.store (1.5f); fx.compMix.store (1.0f);
            fx.compAutoMakeup.store (true);
            break;
    }
    fx.compOn.store (true);
}

void ProCompVisual::resetToDefaults()
{
    fx.compThresholdDb.store (-18.0f); fx.compRatio.store (3.0f); fx.compKneeDb.store (6.0f);
    fx.compAttackMs.store (5.0f); fx.compReleaseMs.store (120.0f);
    fx.compStyle.store (0); fx.compAutoMakeup.store (true); fx.compMakeupDb.store (0.0f);
    fx.compMix.store (1.0f); fx.compScHpfHz.store (20.0f); fx.compLookaheadMs.store (0.0f);
}

void ProCompVisual::tickTelemetry()
{
    const float rawIn = fx.compOn.load() ? std::clamp (fx.compInDb.load (std::memory_order_relaxed), -60.0f, 0.0f) : -60.0f;
    const float rawGr = (fx.compOn.load() && getGrDb) ? std::clamp (getGrDb(), 0.0f, 24.0f) : 0.0f;
    smoothedInDb = rawIn > smoothedInDb ? (smoothedInDb + 0.65f * (rawIn - smoothedInDb))
                                        : std::max (-60.0f, smoothedInDb - 1.6f);
    smoothedGrDb = rawGr > smoothedGrDb ? rawGr : std::max (0.0f, smoothedGrDb * 0.86f);

    const bool isTtm = fx.compOn.load() && fx.compStyle.load() == (int) omx::Compressor::Style::TTM;
    for (size_t b = 0; b < 3; ++b)
    {
        const float target = isTtm ? std::clamp (fx.compTtmBandDb[b].load (std::memory_order_relaxed), -24.0f, 18.0f) : 0.0f;
        smoothedBandDb[b] += (target - smoothedBandDb[b]) * (std::abs (target) > std::abs (smoothedBandDb[b]) ? 0.55f : 0.22f);
    }

    inHist[(size_t) histHead] = smoothedInDb;
    grHist[(size_t) histHead] = smoothedGrDb;
    histHead = (histHead + 1) % 140;
}

void ProCompVisual::drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const
{
    omx::Compressor c;
    fx.syncToComp (c);
    drawMetricChips (g, header,
        {
            { "STYLE",  styleName (c.style), c.style != 0 },
            { "THRESH", juce::String (c.thresholdDb, 1) + " dB", false },
            { "RATIO",  juce::String (c.ratio, 1) + ":1", false },
            { "MAKEUP", fmtSigned (c.makeupDb()) + " dB", false },
            { "GR",     smoothedGrDb < 0.05f ? juce::String ("0.0 dB") : "-" + juce::String (smoothedGrDb, 1) + " dB", smoothedGrDb > 0.2f }
        }, fx.compOn.load());
}

void ProCompVisual::getCurvesArea (juce::Rectangle<float> area, juce::Rectangle<float>& xferOut,
                                   juce::Rectangle<float>& scopeOut, juce::Rectangle<float>& grColOut) const noexcept
{
    const bool isTtm = fx.compStyle.load() == (int) omx::Compressor::Style::TTM;
    grColOut = area.removeFromRight (isTtm ? 66.0f : 44.0f);
    area.removeFromRight (8.0f);
    const float xferW = std::min (area.getHeight() + 18.0f, area.getWidth() * 0.40f);
    xferOut = area.removeFromLeft (xferW);
    xferOut.removeFromBottom (13.0f);
    xferOut.removeFromLeft (24.0f);
    area.removeFromLeft (10.0f);
    scopeOut = area.withTrimmedBottom (13.0f);
}

juce::Point<float> ProCompVisual::threshPos() const noexcept
{
    juce::Rectangle<float> xfer, scope, grCol;
    getCurvesArea (plotRect, xfer, scope, grCol);
    const float thr = fx.compThresholdDb.load();
    return { linX (thr, xfer.getX(), xfer.getWidth(), -60.0f, 0.0f),
             linY (thr, xfer.getY(), xfer.getHeight(), -60.0f, 0.0f) };
}

juce::Point<float> ProCompVisual::ratioPos() const noexcept
{
    juce::Rectangle<float> xfer, scope, grCol;
    getCurvesArea (plotRect, xfer, scope, grCol);
    const float thr = fx.compThresholdDb.load(), ratio = fx.compRatio.load(), knee = fx.compKneeDb.load();
    const float xDb = std::min (-2.0f, std::max (thr + 14.0f, -6.0f));
    const float yDb = xDb - omx::Compressor::staticReductionDb (xDb, thr, ratio, knee);
    return { linX (xDb, xfer.getX(), xfer.getWidth(), -60.0f, 0.0f),
             linY (std::clamp (yDb, -60.0f, 0.0f), xfer.getY(), xfer.getHeight(), -60.0f, 0.0f) };
}

void ProCompVisual::paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const
{
    const auto& t = Theme::p();
    const bool active = fx.compOn.load();
    const bool isTtm = fx.compStyle.load() == (int) omx::Compressor::Style::TTM;
    const float thr = fx.compThresholdDb.load();
    const float ratio = fx.compRatio.load();
    const float knee = fx.compKneeDb.load();

    juce::Rectangle<float> xfer, scope, grCol;
    getCurvesArea (area, xfer, scope, grCol);
    if (xfer.getWidth() < 30.0f || scope.getWidth() < 30.0f) return;

    // 1. Left: Transfer Curve
    for (const float db : { -60.0f, -40.0f, -20.0f, 0.0f })
    {
        const float x = linX (db, xfer.getX(), xfer.getWidth(), -60.0f, 0.0f);
        const float y = linY (db, xfer.getY(), xfer.getHeight(), -60.0f, 0.0f);
        g.setColour (t.line.withAlpha (0.28f));
        g.fillRect (x, xfer.getY(), 1.0f, xfer.getHeight());
        g.fillRect (xfer.getX(), y, xfer.getWidth(), 1.0f);
        g.setFont (Theme::mono (9.0f));
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (x - 12.0f, xfer.getBottom() + 1.0f, 24.0f, 11.0f), juce::Justification::centred);
        if (db != 0.0f)
            g.drawText (juce::String ((int) db), juce::Rectangle<float> (xfer.getX() - 25.0f, y - 5.0f, 22.0f, 10.0f), juce::Justification::centredRight);
    }

    g.setColour (t.line);
    g.drawLine (xfer.getX(), xfer.getBottom(), xfer.getRight(), xfer.getY(), 1.0f);

    juce::Path curve;
    juce::Path upFill;
    constexpr int steps = 64;
    for (int i = 0; i <= steps; ++i)
    {
        const float inDb = -60.0f + 60.0f * (float) i / (float) steps;
        const float outDb = ! active ? inDb
                          : isTtm    ? std::clamp (omx::Compressor::staticTtmOutputDb (inDb, thr, ratio, knee), -60.0f, 0.0f)
                                     : (inDb - omx::Compressor::staticReductionDb (inDb, thr, ratio, knee));
        const float x = linX (inDb, xfer.getX(), xfer.getWidth(), -60.0f, 0.0f);
        const float y = linY (outDb, xfer.getY(), xfer.getHeight(), -60.0f, 0.0f);
        if (i == 0) curve.startNewSubPath (x, y); else curve.lineTo (x, y);

        if (isTtm)
        {
            const float diagY = linY (inDb, xfer.getY(), xfer.getHeight(), -60.0f, 0.0f);
            if (i == 0) upFill.startNewSubPath (x, diagY);
            upFill.lineTo (x, y);
        }
    }
    if (isTtm && active)
    {
        upFill.lineTo (xfer.getRight(), xfer.getY());
        upFill.closeSubPath();
        g.setColour (t.meterLow.withAlpha (0.14f));
        g.fillPath (upFill);
    }

    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (curve, juce::PathStrokeType (2.0f));

    // Live bouncing input signal dot on transfer curve
    if (active && smoothedInDb > -59.0f)
    {
        const float outDb = isTtm
            ? std::clamp (omx::Compressor::staticTtmOutputDb (smoothedInDb, thr, ratio, knee), -60.0f, 0.0f)
            : (smoothedInDb - omx::Compressor::staticReductionDb (smoothedInDb, thr, ratio, knee));
        const float bx = linX (smoothedInDb, xfer.getX(), xfer.getWidth(), -60.0f, 0.0f);
        const float by = linY (outDb, xfer.getY(), xfer.getHeight(), -60.0f, 0.0f);
        g.setColour (t.meterLow.withAlpha (0.85f));
        g.fillEllipse (bx - 3.5f, by - 3.5f, 7.0f, 7.0f);
    }

    drawNodeDot (g, threshPos(), "T", t.accent, active, plotHover == 1, plotDrag == 1);
    drawNodeDot (g, ratioPos(),  "R", t.accent, active, plotHover == 2, plotDrag == 2);

    // 2. Right: Scrolling Real-Time Waveform / GR History
    g.setColour (t.well.withAlpha (0.55f));
    g.fillRoundedRectangle (scope, 4.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (scope.reduced (0.5f), 4.0f, 1.0f);

    const float thrLineY = linY (thr, scope.getY(), scope.getHeight(), -60.0f, 0.0f);
    g.setColour (t.accent.withAlpha (0.45f));
    g.drawLine (scope.getX(), thrLineY, scope.getRight(), thrLineY, 1.0f);

    g.saveState();
    g.reduceClipRegion (scope.toNearestInt());
    drawScrollingTrace (g, scope, inHist, grHist, histHead, -60.0f, 0.0f,
                        t.meterLow.interpolatedWith (t.textDim, 0.3f), t.meterMid, true);
    g.restoreState();
    if (isTtm)
    {
        g.setFont (Theme::mono (9.0f));
        g.setColour (t.accent.withAlpha (0.85f));
        g.drawText ("TTM 3-BAND  90 Hz | 2.5 kHz  UP + DOWN", scope.reduced (6.0f, 4.0f), juce::Justification::topLeft);
    }
    g.setFont (Theme::ui (8.5f, true));
    g.setColour (t.textFaint);
    g.drawText ("LIVE LEVEL & GAIN REDUCTION HISTORY", scope.withTop (scope.getBottom() + 1.0f).withHeight (11.0f),
                juce::Justification::centredLeft);

    // 3. Far Right: 3-Band TTM bidirectional bars (when TTM active) or standard GR column
    if (isTtm)
    {
        g.setFont (Theme::ui (8.5f, true));
        g.setColour (t.textDim);
        g.drawText ("L  M  H", grCol.removeFromTop (13.0f), juce::Justification::centred);
        auto footer = grCol.removeFromBottom (13.0f);
        g.setFont (Theme::mono (9.5f));
        g.setColour (smoothedGrDb > 0.2f ? t.meterMid : t.textDim);
        g.drawText (smoothedGrDb < 0.05f ? "0.0" : "-" + juce::String (smoothedGrDb, 1), footer, juce::Justification::centred);

        const float slotW = grCol.getWidth() / 3.0f;
        const char* tags[3] { "L", "M", "H" };
        for (int b = 0; b < 3; ++b)
        {
            auto bar = grCol.removeFromLeft (slotW).reduced (3.0f, 2.0f);
            g.setColour (t.well);
            g.fillRoundedRectangle (bar, 3.0f);
            g.setColour (t.line);
            g.drawRoundedRectangle (bar.reduced (0.5f), 3.0f, 0.9f);

            const float midY = bar.getCentreY();
            g.setColour (t.line.withAlpha (0.7f));
            g.fillRect (bar.getX() + 1.0f, midY - 0.5f, bar.getWidth() - 2.0f, 1.0f);

            const float valDb = smoothedBandDb[(size_t) b];
            const float halfH = bar.getHeight() * 0.5f - 1.5f;
            const float norm = std::clamp (std::abs (valDb) / 16.0f, 0.0f, 1.0f);
            if (norm > 0.01f && halfH > 1.0f)
            {
                const float hPx = norm * halfH;
                const bool isUp = valDb > 0.0f;
                const auto fill = isUp ? bar.withY (midY - hPx).withHeight (hPx).reduced (1.5f, 0.0f)
                                       : bar.withY (midY).withHeight (hPx).reduced (1.5f, 0.0f);
                g.setColour (isUp ? t.meterLow.withAlpha (0.88f) : t.meterMid.withAlpha (0.88f));
                g.fillRoundedRectangle (fill, 1.5f);
            }
            g.setFont (Theme::ui (7.5f, true));
            g.setColour (t.textFaint);
            g.drawText (tags[b], bar.withTrimmedBottom (2.0f), juce::Justification::centredBottom);
        }
    }
    else
    {
        drawRightVerticalMeter (g, grCol, "GR", smoothedGrDb, 0.0f, 24.0f, t.meterMid, true,
                                smoothedGrDb < 0.05f ? juce::String ("0.0") : "-" + juce::String (smoothedGrDb, 1));
    }

    if (plotDrag != 0)
        drawTagPill (g, xfer, plotDrag == 1 ? threshPos() : ratioPos(),
                     plotDrag == 1 ? ("Thresh " + juce::String (thr, 1) + " dB")
                                   : ("Ratio " + juce::String (ratio, 1) + ":1"));
}

bool ProCompVisual::handlePlotMouseMove (const juce::MouseEvent& e)
{
    int next = 0;
    if (e.position.getDistanceFrom (threshPos()) < 16.0f)      next = 1;
    else if (e.position.getDistanceFrom (ratioPos()) < 16.0f) next = 2;
    if (next == plotHover) return false;
    plotHover = next;
    return true;
}

bool ProCompVisual::handlePlotMouseDown (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xfer, scope, grCol;
    getCurvesArea (plotRect, xfer, scope, grCol);
    if (! xfer.expanded (8.0f).contains (e.position)) return false;

    plotDrag = (e.position.getDistanceFrom (ratioPos()) < e.position.getDistanceFrom (threshPos())) ? 2 : 1;
    dragStartY = e.position.y;
    dragStartRatio = fx.compRatio.load();
    return handlePlotMouseDrag (e);
}

bool ProCompVisual::handlePlotMouseDrag (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xfer, scope, grCol;
    getCurvesArea (plotRect, xfer, scope, grCol);
    if (plotDrag == 1)
    {
        const float thr = std::round (xToLin (e.position.x, xfer.getX(), xfer.getWidth(), -60.0f, 0.0f) * 2.0f) * 0.5f;
        fx.compThresholdDb.store (std::clamp (thr, -60.0f, 0.0f));
        return true;
    }
    if (plotDrag == 2)
    {
        const float dy = e.position.y - dragStartY;
        const float next = std::round (std::clamp (dragStartRatio * std::pow (1.022f, dy), 1.0f, 20.0f) * 10.0f) * 0.1f;
        fx.compRatio.store (next);
        return true;
    }
    return false;
}

void ProCompVisual::handlePlotMouseUp (const juce::MouseEvent&) { plotDrag = 0; }

bool ProCompVisual::handlePlotDoubleClick (const juce::MouseEvent&)
{
    pushHistory();
    fx.compThresholdDb.store (-18.0f);
    fx.compRatio.store (3.0f);
    return true;
}

//==============================================================================
// ProGateVisual (Pro-G style)

ProGateVisual::ProGateVisual (ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
    : ProSuiteVisual (p, std::move (onEdit)), getGrDb (std::move (grFn))
{
    inHist.fill (-80.0f);
    attenHist.fill (0.0f);
    setTooltip ("Drag T to set when the gate opens and F for how far it closes. Drag a pill below to change its value.");

    addPill ({ "THRESH", &fx.gateThresholdDb, -80.0f, 0.0f, 0.5f, -50.0f, 1.0f, false,
               [] (float v) { return juce::String (v, 1) + " dB"; }, {} });
    addPill ({ "HYST", &fx.gateHysteresisDb, 0.0f, 18.0f, 0.5f, 4.0f, 1.0f, false,
               [] (float v) { return juce::String (v, 1) + " dB"; }, {} });
    addPill ({ "RANGE", &fx.gateRangeDb, -80.0f, 0.0f, 0.5f, -40.0f, 1.0f, false,
               [] (float v) { return juce::String (v, 1) + " dB"; }, {} });
    addPill ({ "ATTACK", &fx.gateAttackMs, 0.1f, 100.0f, 0.1f, 1.0f, 1.0f, true,
               [] (float v) { return juce::String (v, 1) + " ms"; }, {} });
    addPill ({ "HOLD", &fx.gateHoldMs, 0.0f, 500.0f, 1.0f, 80.0f, 1.0f, false,
               [] (float v) { return juce::String (juce::roundToInt (v)) + " ms"; }, {} });
    addPill ({ "RELEASE", &fx.gateReleaseMs, 10.0f, 1000.0f, 1.0f, 120.0f, 1.0f, true,
               [] (float v) { return juce::String (juce::roundToInt (v)) + " ms"; }, {} });
    addPill ({ "SC HPF", &fx.gateScHpfHz, 20.0f, 500.0f, 1.0f, 20.0f, 1.0f, true,
               [] (float v) { return v <= 25.0f ? juce::String ("Off") : juce::String (juce::roundToInt (v)) + " Hz"; }, {} });
    addPill ({ "LOOK", &fx.gateLookaheadMs, 0.0f, 10.0f, 0.1f, 0.0f, 1.0f, false,
               [] (float v) { return v < 0.05f ? juce::String ("0 ms") : juce::String (v, 1) + " ms"; }, {} });
}

ProSuiteVisual::Snapshot ProGateVisual::captureState() const
{
    return {
        fx.gateThresholdDb.load(), fx.gateHysteresisDb.load(), fx.gateRangeDb.load(),
        fx.gateAttackMs.load(), fx.gateHoldMs.load(), fx.gateReleaseMs.load(),
        fx.gateScHpfHz.load(), fx.gateLookaheadMs.load()
    };
}

void ProGateVisual::restoreState (const Snapshot& s)
{
    if (s.size() < 8) return;
    fx.gateThresholdDb.store (s[0]); fx.gateHysteresisDb.store (s[1]); fx.gateRangeDb.store (s[2]);
    fx.gateAttackMs.store (s[3]); fx.gateHoldMs.store (s[4]); fx.gateReleaseMs.store (s[5]);
    fx.gateScHpfHz.store (s[6]); fx.gateLookaheadMs.store (s[7]);
}

void ProGateVisual::buildPresetsMenu (juce::PopupMenu& m)
{
    m.addItem (1, "Default Natural");
    m.addSeparator();
    m.addItem (2, "Clean Dialogue");
    m.addItem (3, "Tight Desk Suppressor");
    m.addItem (4, "Gentle Room Expander");
}

void ProGateVisual::applyPresetId (int id)
{
    switch (id)
    {
        case 1: resetToDefaults(); break;
        case 2:
            fx.gateThresholdDb.store (-46.0f); fx.gateHysteresisDb.store (5.0f); fx.gateRangeDb.store (-36.0f);
            fx.gateAttackMs.store (0.8f); fx.gateHoldMs.store (110.0f); fx.gateReleaseMs.store (160.0f);
            fx.gateScHpfHz.store (120.0f); fx.gateLookaheadMs.store (2.5f);
            break;
        case 3:
            fx.gateThresholdDb.store (-38.0f); fx.gateHysteresisDb.store (4.0f); fx.gateRangeDb.store (-60.0f);
            fx.gateAttackMs.store (0.5f); fx.gateHoldMs.store (60.0f); fx.gateReleaseMs.store (90.0f);
            fx.gateScHpfHz.store (180.0f); fx.gateLookaheadMs.store (3.0f);
            break;
        case 4:
            fx.gateThresholdDb.store (-54.0f); fx.gateHysteresisDb.store (6.0f); fx.gateRangeDb.store (-14.0f);
            fx.gateAttackMs.store (2.5f); fx.gateHoldMs.store (140.0f); fx.gateReleaseMs.store (260.0f);
            fx.gateScHpfHz.store (80.0f); fx.gateLookaheadMs.store (1.0f);
            break;
    }
    fx.gateOn.store (true);
}

void ProGateVisual::resetToDefaults()
{
    fx.gateThresholdDb.store (-50.0f); fx.gateHysteresisDb.store (4.0f); fx.gateRangeDb.store (-40.0f);
    fx.gateAttackMs.store (1.0f); fx.gateHoldMs.store (80.0f); fx.gateReleaseMs.store (120.0f);
    fx.gateScHpfHz.store (20.0f); fx.gateLookaheadMs.store (0.0f);
}

void ProGateVisual::tickTelemetry()
{
    const bool on = fx.gateOn.load();
    const float rawIn = on ? std::clamp (fx.gateInDb.load (std::memory_order_relaxed), -80.0f, 0.0f) : -80.0f;
    const float rawAtt = (on && getGrDb) ? std::clamp (getGrDb(), 0.0f, 24.0f) : 0.0f;
    smoothedInDb = rawIn > smoothedInDb ? (smoothedInDb + 0.65f * (rawIn - smoothedInDb))
                                        : std::max (-80.0f, smoothedInDb - 2.0f);
    smoothedAttenDb = rawAtt > smoothedAttenDb ? rawAtt : std::max (0.0f, smoothedAttenDb * 0.85f);
    inHist[(size_t) histHead] = smoothedInDb;
    attenHist[(size_t) histHead] = smoothedAttenDb;
    histHead = (histHead + 1) % 140;
}

void ProGateVisual::drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const
{
    const bool active = fx.gateOn.load();
    const bool closed = active && smoothedAttenDb > 1.0f;
    drawMetricChips (g, header,
        {
            { "THR",   juce::String (fx.gateThresholdDb.load(), 1) + " dB", false },
            { "HYST",  juce::String (fx.gateHysteresisDb.load(), 1) + " dB", false },
            { "RANGE", juce::String (fx.gateRangeDb.load(), 1) + " dB", false },
            { "STATE", ! active ? "OFF" : (closed ? "CLOSED" : "OPEN"), active && ! closed }
        }, active);
}

void ProGateVisual::getSubRects (juce::Rectangle<float> area, juce::Rectangle<float>& xfer,
                                 juce::Rectangle<float>& scope, juce::Rectangle<float>& bar) const noexcept
{
    bar = area.removeFromRight (44.0f);
    area.removeFromRight (8.0f);
    xfer = area.removeFromLeft (std::min (area.getHeight() + 14.0f, area.getWidth() * 0.40f));
    xfer.removeFromBottom (13.0f);
    xfer.removeFromLeft (24.0f);
    area.removeFromLeft (10.0f);
    scope = area.withTrimmedBottom (13.0f);
}

juce::Point<float> ProGateVisual::threshPos (juce::Rectangle<float> xfer) const noexcept
{
    const float thr = fx.gateThresholdDb.load();
    return { linX (thr, xfer.getX(), xfer.getWidth(), -80.0f, 0.0f),
             linY (thr, xfer.getY(), xfer.getHeight(), -80.0f, 0.0f) };
}

juce::Point<float> ProGateVisual::rangePos (juce::Rectangle<float> xfer) const noexcept
{
    return { linX (std::max (-76.0f, fx.gateThresholdDb.load() - 18.0f), xfer.getX(), xfer.getWidth(), -80.0f, 0.0f),
             linY (std::clamp (fx.gateRangeDb.load(), -80.0f, 0.0f), xfer.getY(), xfer.getHeight(), -80.0f, 0.0f) };
}

void ProGateVisual::paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const
{
    const auto& t = Theme::p();
    const bool active = fx.gateOn.load();
    const float thr = fx.gateThresholdDb.load();
    const float hyst = fx.gateHysteresisDb.load();
    const float range = fx.gateRangeDb.load();

    juce::Rectangle<float> xfer, scope, bar;
    getSubRects (area, xfer, scope, bar);
    if (xfer.getWidth() < 30.0f || scope.getWidth() < 30.0f) return;

    for (const float db : { -60.0f, -40.0f, -20.0f, 0.0f })
    {
        const float x = linX (db, xfer.getX(), xfer.getWidth(), -80.0f, 0.0f);
        const float y = linY (db, xfer.getY(), xfer.getHeight(), -80.0f, 0.0f);
        g.setColour (t.line.withAlpha (0.28f));
        g.fillRect (x, xfer.getY(), 1.0f, xfer.getHeight());
        g.fillRect (xfer.getX(), y, xfer.getWidth(), 1.0f);
        g.setFont (Theme::mono (9.0f));
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (x - 12.0f, xfer.getBottom() + 1.0f, 24.0f, 11.0f), juce::Justification::centred);
        if (db != 0.0f)
            g.drawText (juce::String ((int) db), juce::Rectangle<float> (xfer.getX() - 25.0f, y - 5.0f, 22.0f, 10.0f), juce::Justification::centredRight);
    }

    const float xClose = linX (std::max (-80.0f, thr - hyst), xfer.getX(), xfer.getWidth(), -80.0f, 0.0f);
    const float xOpen  = linX (thr, xfer.getX(), xfer.getWidth(), -80.0f, 0.0f);
    g.setColour (t.accent.withAlpha (0.14f));
    g.fillRect (xClose, xfer.getY(), std::max (2.0f, xOpen - xClose), xfer.getHeight());

    juce::Path p;
    p.startNewSubPath (linX (-80.0f, xfer.getX(), xfer.getWidth(), -80.0f, 0.0f),
                       linY (active ? std::max (-80.0f, -80.0f + range) : -80.0f, xfer.getY(), xfer.getHeight(), -80.0f, 0.0f));
    p.lineTo (xOpen, linY (active ? std::clamp (thr + range, -80.0f, 0.0f) : thr, xfer.getY(), xfer.getHeight(), -80.0f, 0.0f));
    p.lineTo (xOpen, linY (thr, xfer.getY(), xfer.getHeight(), -80.0f, 0.0f));
    p.lineTo (linX (0.0f, xfer.getX(), xfer.getWidth(), -80.0f, 0.0f), linY (0.0f, xfer.getY(), xfer.getHeight(), -80.0f, 0.0f));
    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (p, juce::PathStrokeType (2.0f));

    drawNodeDot (g, threshPos (xfer), "T", t.accent, active, plotHover == 1, plotDrag == 1);
    drawNodeDot (g, rangePos (xfer),  "F", t.accent, active, plotHover == 2, plotDrag == 2);

    g.setColour (t.well.withAlpha (0.55f));
    g.fillRoundedRectangle (scope, 4.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (scope.reduced (0.5f), 4.0f, 1.0f);
    const float openY  = linY (thr, scope.getY(), scope.getHeight(), -80.0f, 0.0f);
    const float closeY = linY (std::max (-80.0f, thr - hyst), scope.getY(), scope.getHeight(), -80.0f, 0.0f);
    g.setColour (t.accent.withAlpha (0.12f));
    g.fillRect (scope.getX(), openY, scope.getWidth(), std::max (1.5f, closeY - openY));
    g.setColour (t.accent.withAlpha (0.5f));
    g.drawLine (scope.getX(), openY, scope.getRight(), openY, 1.0f);

    g.saveState();
    g.reduceClipRegion (scope.toNearestInt());
    drawScrollingTrace (g, scope, inHist, attenHist, histHead, -80.0f, 0.0f,
                        t.meterLow, t.meterHigh, true);
    g.restoreState();
    g.setFont (Theme::ui (8.5f, true));
    g.setColour (t.textFaint);
    g.drawText ("DETECTOR LEVEL & GATE ATTENUATION HISTORY", scope.withTop (scope.getBottom() + 1.0f).withHeight (11.0f),
                juce::Justification::centredLeft);

    drawRightVerticalMeter (g, bar, "ATTEN", smoothedAttenDb, 0.0f, 24.0f,
                            smoothedAttenDb > 1.0f ? t.accent : t.meterLow, true,
                            smoothedAttenDb < 0.05f ? juce::String ("0.0") : "-" + juce::String (smoothedAttenDb, 1));

    if (plotDrag != 0)
        drawTagPill (g, xfer, plotDrag == 1 ? threshPos (xfer) : rangePos (xfer),
                     plotDrag == 1 ? ("Thresh " + juce::String (thr, 1) + " dB")
                                   : ("Range " + juce::String (range, 1) + " dB"));
}

bool ProGateVisual::handlePlotMouseMove (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xfer, scope, bar;
    getSubRects (plotRect, xfer, scope, bar);
    int next = 0;
    if (e.position.getDistanceFrom (threshPos (xfer)) < 16.0f)     next = 1;
    else if (e.position.getDistanceFrom (rangePos (xfer)) < 16.0f) next = 2;
    if (next == plotHover) return false;
    plotHover = next;
    return true;
}

bool ProGateVisual::handlePlotMouseDown (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xfer, scope, bar;
    getSubRects (plotRect, xfer, scope, bar);
    if (! xfer.expanded (8.0f).contains (e.position)) return false;
    plotDrag = (e.position.getDistanceFrom (rangePos (xfer)) < e.position.getDistanceFrom (threshPos (xfer))) ? 2 : 1;
    dragStartY = e.position.y;
    dragStartRange = fx.gateRangeDb.load();
    return handlePlotMouseDrag (e);
}

bool ProGateVisual::handlePlotMouseDrag (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xfer, scope, bar;
    getSubRects (plotRect, xfer, scope, bar);
    if (plotDrag == 1)
    {
        const float thr = std::round (xToLin (e.position.x, xfer.getX(), xfer.getWidth(), -80.0f, 0.0f) * 2.0f) * 0.5f;
        fx.gateThresholdDb.store (std::clamp (thr, -80.0f, 0.0f));
        return true;
    }
    if (plotDrag == 2)
    {
        const float next = std::round (yToLin (e.position.y, xfer.getY(), xfer.getHeight(), -80.0f, 0.0f) * 2.0f) * 0.5f;
        fx.gateRangeDb.store (std::clamp (next, -80.0f, 0.0f));
        return true;
    }
    return false;
}

void ProGateVisual::handlePlotMouseUp (const juce::MouseEvent&) { plotDrag = 0; }

bool ProGateVisual::handlePlotDoubleClick (const juce::MouseEvent&)
{
    pushHistory();
    fx.gateThresholdDb.store (-50.0f);
    fx.gateRangeDb.store (-40.0f);
    return true;
}

//==============================================================================
// ProDeEssVisual (Pro-DS style)

ProDeEssVisual::ProDeEssVisual (MixerEngine& e, ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
    : ProSuiteVisual (p, std::move (onEdit)), engine (e), getGrDb (std::move (grFn))
{
    scHist.fill (-80.0f);
    cutHist.fill (0.0f);
    setTooltip ("Drag the node to pick the harsh frequency and the most it may cut. Drag the left bar to set when it reacts.");

    addPill ({ "THRESH", &fx.deessThresholdDb, -60.0f, 0.0f, 0.5f, -30.0f, 1.0f, false,
               [] (float v) { return juce::String (v, 1) + " dB"; }, {} });
    addPill ({ "MAX CUT", &fx.deessMaxDb, 0.0f, 20.0f, 0.5f, 10.0f, 1.0f, false,
               [] (float v) { return "-" + juce::String (v, 1) + " dB"; }, {} });
    addPill ({ "DETECT HZ", &fx.deessFreqHz, 2500.0f, 12000.0f, 25.0f, 6500.0f, 1.0f, true,
               [] (float v) { return v >= 1000.0f ? juce::String (v / 1000.0f, 2) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz"; }, {} });

    addChip ({ "Mode",
               [this] { return fx.deessWideband.load() ? "Mode: Wideband" : "Mode: Split"; },
               [this] { return fx.deessWideband.load(); },
               [this] (juce::Rectangle<int>) { pushHistory(); fx.deessWideband.store (! fx.deessWideband.load()); notifyChanged(); },
               108.0f });

    addChip ({ "Listen",
               [] { return "Audition Sibilance"; },
               [this] { return fx.deessListen.load(); },
               [this] (juce::Rectangle<int>) { fx.deessListen.store (! fx.deessListen.load()); repaint(); },
               118.0f });
}

ProDeEssVisual::~ProDeEssVisual()
{
    fx.deessListen.store (false);
}

ProSuiteVisual::Snapshot ProDeEssVisual::captureState() const
{
    return { fx.deessThresholdDb.load(), fx.deessMaxDb.load(), fx.deessFreqHz.load(), fx.deessWideband.load() ? 1.0f : 0.0f };
}

void ProDeEssVisual::restoreState (const Snapshot& s)
{
    if (s.size() < 4) return;
    fx.deessThresholdDb.store (s[0]); fx.deessMaxDb.store (s[1]);
    fx.deessFreqHz.store (s[2]); fx.deessWideband.store (s[3] > 0.5f);
}

void ProDeEssVisual::buildPresetsMenu (juce::PopupMenu& m)
{
    m.addItem (1, "Default Vocal (6.5 kHz Split)");
    m.addSeparator();
    m.addItem (2, "Crisp Female / High Sibilance (7.5 kHz)");
    m.addItem (3, "Male Dialogue Clean (5.2 kHz)");
    m.addItem (4, "Single Vocal Wideband");
}

void ProDeEssVisual::applyPresetId (int id)
{
    switch (id)
    {
        case 1: resetToDefaults(); break;
        case 2: fx.deessThresholdDb.store (-32.0f); fx.deessMaxDb.store (11.0f); fx.deessFreqHz.store (7500.0f); fx.deessWideband.store (false); break;
        case 3: fx.deessThresholdDb.store (-28.0f); fx.deessMaxDb.store (9.0f);  fx.deessFreqHz.store (5200.0f); fx.deessWideband.store (false); break;
        case 4: fx.deessThresholdDb.store (-30.0f); fx.deessMaxDb.store (12.0f); fx.deessFreqHz.store (6400.0f); fx.deessWideband.store (true);  break;
    }
    fx.deessOn.store (true);
}

void ProDeEssVisual::resetToDefaults()
{
    fx.deessThresholdDb.store (-30.0f); fx.deessMaxDb.store (10.0f);
    fx.deessFreqHz.store (6500.0f); fx.deessWideband.store (false);
}

void ProDeEssVisual::tickTelemetry()
{
    const bool on = fx.deessOn.load();
    const float rawSc = on ? std::clamp (fx.deessScDb.load (std::memory_order_relaxed), -80.0f, 0.0f) : -80.0f;
    const float rawCut = (on && getGrDb) ? std::clamp (getGrDb(), 0.0f, 20.0f) : 0.0f;
    smoothedScDb = rawSc > smoothedScDb ? (smoothedScDb + 0.65f * (rawSc - smoothedScDb))
                                        : std::max (-80.0f, smoothedScDb - 2.0f);
    smoothedCutDb = rawCut > smoothedCutDb ? rawCut : std::max (0.0f, smoothedCutDb * 0.84f);
    scHist[(size_t) histHead] = smoothedScDb;
    cutHist[(size_t) histHead] = smoothedCutDb;
    histHead = (histHead + 1) % 140;
}

void ProDeEssVisual::drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const
{
    const float hz = fx.deessFreqHz.load();
    drawMetricChips (g, header,
        {
            { "MODE",   fx.deessWideband.load() ? "Wideband" : "Split", fx.deessWideband.load() },
            { "DETECT", hz >= 1000.0f ? juce::String (hz / 1000.0f, 2) + " kHz" : juce::String ((int) hz), false },
            { "THR",    juce::String (fx.deessThresholdDb.load(), 1) + " dB", false },
            { "CUT",    smoothedCutDb < 0.05f ? juce::String ("0.0 dB") : "-" + juce::String (smoothedCutDb, 1) + " dB", smoothedCutDb > 0.2f }
        }, fx.deessOn.load());
}

void ProDeEssVisual::getSubRects (juce::Rectangle<float> area, juce::Rectangle<float>& thrLane,
                                  juce::Rectangle<float>& freqPlot, juce::Rectangle<float>& scope) const noexcept
{
    thrLane = area.removeFromLeft (44.0f);
    area.removeFromLeft (8.0f);
    scope = area.removeFromBottom (area.getHeight() * 0.34f);
    area.removeFromBottom (8.0f);
    freqPlot = area.withTrimmedBottom (13.0f);
}

juce::Point<float> ProDeEssVisual::detectorNodePos (juce::Rectangle<float> fp) const noexcept
{
    const double sr = engine.getSampleRate() > 0.0 ? engine.getSampleRate() : 48000.0;
    const float detectHz = omx::DeEsser::clampDetectorHz (fx.deessFreqHz.load(), sr);
    return { logFreqX (detectHz, fp.getX(), fp.getWidth(), 500.0f, 20000.0f),
             linY (-fx.deessMaxDb.load(), fp.getY(), fp.getHeight(), -22.0f, 4.0f) };
}

void ProDeEssVisual::paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const
{
    const auto& t = Theme::p();
    const bool active = fx.deessOn.load();
    const double sr = engine.getSampleRate() > 0.0 ? engine.getSampleRate() : 48000.0;
    const float detectHz = omx::DeEsser::clampDetectorHz (fx.deessFreqHz.load(), sr);
    const float shelfHz  = omx::DeEsser::shelfFrequencyFor (detectHz);
    const float maxCut   = fx.deessMaxDb.load();
    const float thr      = fx.deessThresholdDb.load();

    juce::Rectangle<float> thrLane, fp, scope;
    getSubRects (area, thrLane, fp, scope);

    // 1. Threshold meter bar
    drawRightVerticalMeter (g, thrLane, "SIB SC", smoothedScDb, -60.0f, 0.0f,
                            smoothedScDb > thr ? t.accent : t.meterLow, false, juce::String ((int) thr));
    const float ty = linY (thr, thrLane.getY() + 14.0f, thrLane.getHeight() - 28.0f, -60.0f, 0.0f);
    g.setColour (active ? t.accent : t.textFaint);
    g.fillRoundedRectangle (thrLane.getX() + 4.0f, ty - 2.0f, thrLane.getWidth() - 8.0f, 4.0f, 1.5f);

    // 2. Frequency plot (detector bandpass + dynamic high-shelf reduction)
    for (const float f : { 1000.0f, 2500.0f, 4500.0f, 6500.0f, 10000.0f, 16000.0f })
    {
        const float x = logFreqX (f, fp.getX(), fp.getWidth(), 500.0f, 20000.0f);
        g.setColour (t.line.withAlpha (0.28f));
        g.fillRect (x, fp.getY(), 1.0f, fp.getHeight());
        g.setFont (Theme::mono (9.0f));
        g.setColour (t.textFaint);
        g.drawText (f >= 1000.0f ? juce::String (f / 1000.0f, 1) + "k" : juce::String ((int) f),
                    juce::Rectangle<float> (x - 16.0f, fp.getBottom() + 1.0f, 32.0f, 11.0f), juce::Justification::centred);
    }

    const float zeroY = linY (0.0f, fp.getY(), fp.getHeight(), -22.0f, 4.0f);
    g.setColour (t.controlEdge.withAlpha (0.5f));
    g.fillRect (fp.getX(), zeroY, fp.getWidth(), 1.0f);

    Biquad bp, maxSh, liveSh;
    bp.setBandPass (sr, detectHz, 1.4);
    maxSh.setHighShelf (sr, shelfHz, -maxCut);
    liveSh.setHighShelf (sr, shelfHz, active ? -smoothedCutDb : 0.0);

    juce::Path bpArea, maxC, liveC, liveFill;
    constexpr int steps = 96;
    for (int i = 0; i <= steps; ++i)
    {
        const float frac = (float) i / (float) steps;
        const float x = fp.getX() + frac * fp.getWidth();
        const float hz = 500.0f * std::pow (20000.0f / 500.0f, frac);
        const float bpW = std::clamp ((evalBqDb (bp, hz, sr) + 18.0f) / 18.0f, 0.0f, 1.0f);
        const float by = fp.getBottom() - bpW * (fp.getHeight() * 0.35f);
        const float my = linY (fx.deessWideband.load() ? -maxCut : std::clamp (evalBqDb (maxSh, hz, sr), -22.0f, 4.0f), fp.getY(), fp.getHeight(), -22.0f, 4.0f);
        const float ly = linY (fx.deessWideband.load() ? (active ? -smoothedCutDb : 0.0f) : std::clamp (evalBqDb (liveSh, hz, sr), -22.0f, 4.0f), fp.getY(), fp.getHeight(), -22.0f, 4.0f);
        if (i == 0)
        {
            bpArea.startNewSubPath (x, fp.getBottom()); bpArea.lineTo (x, by);
            maxC.startNewSubPath (x, my); liveC.startNewSubPath (x, ly);
            liveFill.startNewSubPath (x, zeroY); liveFill.lineTo (x, ly);
        }
        else
        {
            bpArea.lineTo (x, by); maxC.lineTo (x, my); liveC.lineTo (x, ly); liveFill.lineTo (x, ly);
        }
    }
    bpArea.lineTo (fp.getRight(), fp.getBottom()); bpArea.closeSubPath();
    liveFill.lineTo (fp.getRight(), zeroY); liveFill.closeSubPath();

    g.saveState();
    g.reduceClipRegion (fp.toNearestInt());
    g.setColour (t.meterLow.withAlpha (0.14f)); g.fillPath (bpArea);
    g.setColour ((active ? t.accent : t.textFaint).withAlpha (0.45f)); g.strokePath (maxC, juce::PathStrokeType (1.2f));
    g.setColour (t.accent.withAlpha (active ? 0.24f : 0.08f)); g.fillPath (liveFill);
    g.setColour (active ? t.accent : t.textFaint); g.strokePath (liveC, juce::PathStrokeType (2.0f));
    g.restoreState();

    const auto nPos = detectorNodePos (fp);
    drawNodeDot (g, nPos, "D", t.accent, active, plotHover == 2, plotDrag == 2);

    // 3. Lower scrolling reduction history
    g.setColour (t.well.withAlpha (0.55f));
    g.fillRoundedRectangle (scope, 4.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (scope.reduced (0.5f), 4.0f, 1.0f);
    g.saveState();
    g.reduceClipRegion (scope.toNearestInt());
    drawScrollingTrace (g, scope, scHist, cutHist, histHead, -80.0f, 0.0f, t.meterLow, t.accent, true);
    g.restoreState();

    if (plotDrag == 2)
        drawTagPill (g, fp, nPos, juce::String (detectHz / 1000.0f, 2) + " kHz   Max -" + juce::String (maxCut, 1) + " dB");
}

bool ProDeEssVisual::handlePlotMouseMove (const juce::MouseEvent& e)
{
    juce::Rectangle<float> tl, fp, sc;
    getSubRects (plotRect, tl, fp, sc);
    const int next = (e.position.getDistanceFrom (detectorNodePos (fp)) < 16.0f) ? 2 : 0;
    if (next == plotHover) return false;
    plotHover = next;
    return true;
}

bool ProDeEssVisual::handlePlotMouseDown (const juce::MouseEvent& e)
{
    juce::Rectangle<float> tl, fp, sc;
    getSubRects (plotRect, tl, fp, sc);
    if (tl.contains (e.position))      plotDrag = 1;
    else if (fp.contains (e.position)) plotDrag = 2;
    else                               return false;
    return handlePlotMouseDrag (e);
}

bool ProDeEssVisual::handlePlotMouseDrag (const juce::MouseEvent& e)
{
    juce::Rectangle<float> tl, fp, sc;
    getSubRects (plotRect, tl, fp, sc);
    if (plotDrag == 1)
    {
        const float thr = std::round (yToLin (e.position.y, tl.getY() + 14.0f, tl.getHeight() - 28.0f, -60.0f, 0.0f) * 2.0f) * 0.5f;
        fx.deessThresholdDb.store (std::clamp (thr, -60.0f, 0.0f));
        return true;
    }
    if (plotDrag == 2)
    {
        const float hz = xToLogFreq (e.position.x, fp.getX(), fp.getWidth(), 500.0f, 20000.0f);
        const float cut = -yToLin (e.position.y, fp.getY(), fp.getHeight(), -22.0f, 4.0f);
        fx.deessFreqHz.store (std::clamp (std::round (hz / 25.0f) * 25.0f, 2500.0f, 12000.0f));
        fx.deessMaxDb.store (std::clamp (std::round (cut * 2.0f) * 0.5f, 0.0f, 20.0f));
        return true;
    }
    return false;
}

void ProDeEssVisual::handlePlotMouseUp (const juce::MouseEvent&) { plotDrag = 0; }

bool ProDeEssVisual::handlePlotDoubleClick (const juce::MouseEvent&)
{
    pushHistory();
    fx.deessFreqHz.store (6500.0f);
    fx.deessMaxDb.store (10.0f);
    return true;
}

//==============================================================================
// ProDuckVisual

ProDuckVisual::ProDuckVisual (MixerEngine& e, ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
    : ProSuiteVisual (p, std::move (onEdit)), engine (e), getGrDb (std::move (grFn))
{
    scHist.fill (-80.0f);
    duckHist.fill (0.0f);
    setTooltip ("Drag D to set how loud the trigger must be and how far this strip dips. Attack, Hold and Release are below.");

    addPill ({ "THRESH", &fx.duckThresholdDb, -80.0f, 0.0f, 0.5f, -40.0f, 1.0f, false,
               [] (float v) { return juce::String (v, 1) + " dB"; }, {} });
    addPill ({ "DEPTH", &fx.duckDepthDb, -40.0f, 0.0f, 0.5f, -12.0f, 1.0f, false,
               [] (float v) { return juce::String (v, 1) + " dB"; }, {} });
    addPill ({ "ATTACK", &fx.duckAttackMs, 1.0f, 100.0f, 0.5f, 8.0f, 1.0f, true,
               [] (float v) { return juce::String (v, 1) + " ms"; }, {} });
    addPill ({ "HOLD", &fx.duckHoldMs, 0.0f, 500.0f, 5.0f, 60.0f, 1.0f, false,
               [] (float v) { return juce::String (juce::roundToInt (v)) + " ms"; }, {} });
    addPill ({ "RELEASE", &fx.duckReleaseMs, 20.0f, 1500.0f, 5.0f, 200.0f, 1.0f, true,
               [] (float v) { return juce::String (juce::roundToInt (v)) + " ms"; }, {} });
    addPill ({ "SC HPF", &fx.duckScHpfHz, 20.0f, 500.0f, 1.0f, 20.0f, 1.0f, true,
               [] (float v) { return v <= 20.5f ? juce::String ("Off") : juce::String (juce::roundToInt (v)) + " Hz"; }, {} });
    addPill ({ "SC LPF", &fx.duckScLpfHz, 1000.0f, 20000.0f, 100.0f, 20000.0f, 1.0f, true,
               [] (float v) { return v >= 19990.0f ? juce::String ("Off") : (v >= 1000.0f ? juce::String (v / 1000.0f, 1) + "k" : juce::String (juce::roundToInt (v)) + " Hz"); }, {} });
}

ProSuiteVisual::Snapshot ProDuckVisual::captureState() const
{
    return { fx.duckThresholdDb.load(), fx.duckDepthDb.load(), fx.duckAttackMs.load(),
             fx.duckHoldMs.load(), fx.duckReleaseMs.load(), fx.duckScHpfHz.load(), fx.duckScLpfHz.load() };
}

void ProDuckVisual::restoreState (const Snapshot& s)
{
    if (s.size() < 5) return;
    fx.duckThresholdDb.store (s[0]); fx.duckDepthDb.store (s[1]);
    fx.duckAttackMs.store (s[2]); fx.duckHoldMs.store (s[3]); fx.duckReleaseMs.store (s[4]);
    if (s.size() >= 7)
    {
        fx.duckScHpfHz.store (s[5]);
        fx.duckScLpfHz.store (s[6]);
    }
}

void ProDuckVisual::buildPresetsMenu (juce::PopupMenu& m)
{
    m.addItem (1, "Default (-12 dB Moderate)");
    m.addSeparator();
    m.addItem (2, "Broadcast Voiceover Bed (-16 dB)");
    m.addItem (3, "Subtle Podcast Music (-6 dB)");
    m.addItem (4, "Heavy DJ / Pump (-24 dB)");
}

void ProDuckVisual::applyPresetId (int id)
{
    switch (id)
    {
        case 1: resetToDefaults(); break;
        case 2: fx.duckThresholdDb.store (-38.0f); fx.duckDepthDb.store (-16.0f); fx.duckAttackMs.store (6.0f); fx.duckHoldMs.store (120.0f); fx.duckReleaseMs.store (280.0f); break;
        case 3: fx.duckThresholdDb.store (-42.0f); fx.duckDepthDb.store (-6.0f);  fx.duckAttackMs.store (12.0f); fx.duckHoldMs.store (90.0f); fx.duckReleaseMs.store (320.0f); break;
        case 4: fx.duckThresholdDb.store (-34.0f); fx.duckDepthDb.store (-24.0f); fx.duckAttackMs.store (2.5f); fx.duckHoldMs.store (30.0f); fx.duckReleaseMs.store (110.0f); break;
    }
    fx.duckOn.store (true);
}

void ProDuckVisual::resetToDefaults()
{
    fx.duckThresholdDb.store (-40.0f); fx.duckDepthDb.store (-12.0f);
    fx.duckAttackMs.store (8.0f); fx.duckHoldMs.store (60.0f); fx.duckReleaseMs.store (200.0f);
    fx.duckScHpfHz.store (20.0f); fx.duckScLpfHz.store (20000.0f);
}

void ProDuckVisual::tickTelemetry()
{
    const float rawSc = std::clamp (fx.duckScDb.load (std::memory_order_relaxed), -80.0f, 0.0f);
    const float rawDk = (fx.duckOn.load() && getGrDb) ? std::clamp (getGrDb(), 0.0f, 40.0f) : 0.0f;
    smoothedScDb = rawSc > smoothedScDb ? (smoothedScDb + 0.65f * (rawSc - smoothedScDb))
                                        : std::max (-80.0f, smoothedScDb - 2.0f);
    smoothedDuckDb = rawDk > smoothedDuckDb ? rawDk : std::max (0.0f, smoothedDuckDb * 0.85f);
    scHist[(size_t) histHead] = smoothedScDb;
    duckHist[(size_t) histHead] = smoothedDuckDb;
    histHead = (histHead + 1) % 140;
}

void ProDuckVisual::drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const
{
    const int src = fx.duckSource.load();
    const juce::String srcName = juce::isPositiveAndBelow (src, kNumStrips) ? engine.getStripName (src) : "None";
    drawMetricChips (g, header,
        {
            { "KEY",   srcName, src >= 0 },
            { "THR",   juce::String (fx.duckThresholdDb.load(), 1) + " dB", false },
            { "DEPTH", juce::String (fx.duckDepthDb.load(), 1) + " dB", false },
            { "DUCK",  smoothedDuckDb < 0.05f ? juce::String ("0.0 dB") : "-" + juce::String (smoothedDuckDb, 1) + " dB", smoothedDuckDb > 0.2f }
        }, fx.duckOn.load());
}

void ProDuckVisual::getSubRects (juce::Rectangle<float> area, juce::Rectangle<float>& xfer,
                                 juce::Rectangle<float>& scope, juce::Rectangle<float>& bar) const noexcept
{
    bar = area.removeFromRight (44.0f);
    area.removeFromRight (8.0f);
    xfer = area.removeFromLeft (std::min (area.getHeight() + 14.0f, area.getWidth() * 0.40f));
    xfer.removeFromBottom (13.0f);
    xfer.removeFromLeft (24.0f);
    area.removeFromLeft (10.0f);
    scope = area.withTrimmedBottom (13.0f);
}

juce::Point<float> ProDuckVisual::duckNodePos (juce::Rectangle<float> xfer) const noexcept
{
    return { linX (fx.duckThresholdDb.load(), xfer.getX(), xfer.getWidth(), -80.0f, 0.0f),
             linY (fx.duckDepthDb.load(), xfer.getY(), xfer.getHeight(), -40.0f, 0.0f) };
}

void ProDuckVisual::paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const
{
    const auto& t = Theme::p();
    const bool active = fx.duckOn.load();
    const float thr = fx.duckThresholdDb.load();
    const float depth = fx.duckDepthDb.load();

    juce::Rectangle<float> xfer, scope, bar;
    getSubRects (area, xfer, scope, bar);
    if (xfer.getWidth() < 30.0f || scope.getWidth() < 30.0f) return;

    for (const float db : { -60.0f, -40.0f, -20.0f, 0.0f })
    {
        const float x = linX (db, xfer.getX(), xfer.getWidth(), -80.0f, 0.0f);
        g.setColour (t.line.withAlpha (0.28f));
        g.fillRect (x, xfer.getY(), 1.0f, xfer.getHeight());
        g.setFont (Theme::mono (9.0f));
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (x - 12.0f, xfer.getBottom() + 1.0f, 24.0f, 11.0f), juce::Justification::centred);
    }
    for (const float db : { -30.0f, -20.0f, -10.0f, 0.0f })
    {
        const float y = linY (db, xfer.getY(), xfer.getHeight(), -40.0f, 0.0f);
        g.setColour (t.line.withAlpha (0.28f));
        g.fillRect (xfer.getX(), y, xfer.getWidth(), 1.0f);
        g.setFont (Theme::mono (9.0f));
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (xfer.getX() - 25.0f, y - 5.0f, 22.0f, 10.0f), juce::Justification::centredRight);
    }

    const float tx = linX (thr, xfer.getX(), xfer.getWidth(), -80.0f, 0.0f);
    const float dy = linY (active ? depth : 0.0f, xfer.getY(), xfer.getHeight(), -40.0f, 0.0f);
    const float y0 = linY (0.0f, xfer.getY(), xfer.getHeight(), -40.0f, 0.0f);
    juce::Path p;
    p.startNewSubPath (xfer.getX(), y0);
    p.lineTo (tx, y0);
    p.lineTo (tx, dy);
    p.lineTo (xfer.getRight(), dy);
    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (p, juce::PathStrokeType (2.0f));

    const auto np = duckNodePos (xfer);
    drawNodeDot (g, np, "D", t.accent, active, plotHover, plotDrag);

    g.setColour (t.well.withAlpha (0.55f));
    g.fillRoundedRectangle (scope, 4.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (scope.reduced (0.5f), 4.0f, 1.0f);
    const float tlY = linY (thr, scope.getY(), scope.getHeight(), -80.0f, 0.0f);
    g.setColour (t.accent.withAlpha (0.5f));
    g.drawLine (scope.getX(), tlY, scope.getRight(), tlY, 1.0f);

    g.saveState();
    g.reduceClipRegion (scope.toNearestInt());
    drawScrollingTrace (g, scope, scHist, duckHist, histHead, -80.0f, 0.0f, t.meterLow, t.accent, true);
    g.restoreState();
    g.setFont (Theme::ui (8.5f, true));
    g.setColour (t.textFaint);
    g.drawText ("SIDECHAIN KEY vs DUCK ENVELOPE", scope.withTop (scope.getBottom() + 1.0f).withHeight (11.0f),
                juce::Justification::centredLeft);

    drawRightVerticalMeter (g, bar, "DUCK", smoothedDuckDb, 0.0f, 24.0f, t.accent, true,
                            smoothedDuckDb < 0.05f ? juce::String ("0.0") : "-" + juce::String (smoothedDuckDb, 1));

    if (plotDrag)
        drawTagPill (g, xfer, np, "Thresh " + juce::String (thr, 1) + "  Depth " + juce::String (depth, 1));
}

bool ProDuckVisual::handlePlotMouseMove (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xf, sc, b;
    getSubRects (plotRect, xf, sc, b);
    const bool h = e.position.getDistanceFrom (duckNodePos (xf)) < 16.0f;
    if (h == plotHover) return false;
    plotHover = h;
    return true;
}

bool ProDuckVisual::handlePlotMouseDown (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xf, sc, b;
    getSubRects (plotRect, xf, sc, b);
    if (! xf.expanded (8.0f).contains (e.position)) return false;
    plotDrag = true;
    return handlePlotMouseDrag (e);
}

bool ProDuckVisual::handlePlotMouseDrag (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xf, sc, b;
    getSubRects (plotRect, xf, sc, b);
    fx.duckThresholdDb.store (std::clamp (std::round (xToLin (e.position.x, xf.getX(), xf.getWidth(), -80.0f, 0.0f) * 2.0f) * 0.5f, -80.0f, 0.0f));
    fx.duckDepthDb.store (std::clamp (std::round (yToLin (e.position.y, xf.getY(), xf.getHeight(), -40.0f, 0.0f) * 2.0f) * 0.5f, -40.0f, 0.0f));
    return true;
}

void ProDuckVisual::handlePlotMouseUp (const juce::MouseEvent&) { plotDrag = false; }

bool ProDuckVisual::handlePlotDoubleClick (const juce::MouseEvent&)
{
    pushHistory();
    fx.duckThresholdDb.store (-40.0f);
    fx.duckDepthDb.store (-12.0f);
    return true;
}

//==============================================================================
// ProReverbVisual (Pro-R style)

ProReverbVisual::ProReverbVisual (ProcessingParams& p, std::function<void()> onEdit)
    : ProSuiteVisual (p, std::move (onEdit))
{
    setTooltip ("Drag R to set room size and mix. Shape the tail with the pills below.");

    addPill ({ "ROOM", &fx.reverbRoom, 0.0f, 1.0f, 0.01f, 0.45f, 100.0f, false,
               [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }, {} });
    addPill ({ "DAMPING", &fx.reverbDamp, 0.0f, 1.0f, 0.01f, 0.50f, 100.0f, false,
               [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }, {} });
    addPill ({ "PRE-DLY", &fx.reverbPreDelayMs, 0.0f, 100.0f, 1.0f, 15.0f, 1.0f, false,
               [] (float v) { return juce::String (juce::roundToInt (v)) + " ms"; }, {} });
    addPill ({ "BRIGHT", &fx.reverbBrightness, -1.0f, 1.0f, 0.02f, 0.0f, 100.0f, false,
               [] (float v) { return fmtSigned (v * 100.0f, 0) + "%"; }, {} });
    addPill ({ "LOW CUT", &fx.reverbHpfHz, 20.0f, 500.0f, 2.0f, 120.0f, 1.0f, true,
               [] (float v) { return juce::String (juce::roundToInt (v)) + " Hz"; }, {} });
    addPill ({ "WIDTH", &fx.reverbWidth, 0.0f, 1.0f, 0.01f, 1.0f, 100.0f, false,
               [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }, {} });
    addPill ({ "MIX", &fx.reverbMix, 0.0f, 1.0f, 0.01f, 0.20f, 100.0f, false,
               [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }, {} });
}

ProSuiteVisual::Snapshot ProReverbVisual::captureState() const
{
    return {
        fx.reverbRoom.load(), fx.reverbDamp.load(), fx.reverbPreDelayMs.load(),
        fx.reverbWidth.load(), fx.reverbMix.load(), fx.reverbBrightness.load(), fx.reverbHpfHz.load()
    };
}

void ProReverbVisual::restoreState (const Snapshot& s)
{
    if (s.size() < 7) return;
    fx.reverbRoom.store (s[0]); fx.reverbDamp.store (s[1]); fx.reverbPreDelayMs.store (s[2]);
    fx.reverbWidth.store (s[3]); fx.reverbMix.store (s[4]); fx.reverbBrightness.store (s[5]); fx.reverbHpfHz.store (s[6]);
}

void ProReverbVisual::buildPresetsMenu (juce::PopupMenu& m)
{
    m.addItem (1, "Default Studio Room");
    m.addSeparator();
    m.addItem (2, "Intimate Vocal Booth");
    m.addItem (3, "Broadcast Plate (Bright)");
    m.addItem (4, "Warm Lush Hall");
    m.addItem (5, "Wide Ambience");
}

void ProReverbVisual::applyPresetId (int id)
{
    switch (id)
    {
        case 1: resetToDefaults(); break;
        case 2: fx.reverbRoom.store (0.28f); fx.reverbDamp.store (0.65f); fx.reverbPreDelayMs.store (8.0f);  fx.reverbBrightness.store (-0.25f); fx.reverbHpfHz.store (180.0f); fx.reverbWidth.store (0.65f); fx.reverbMix.store (0.14f); break;
        case 3: fx.reverbRoom.store (0.52f); fx.reverbDamp.store (0.35f); fx.reverbPreDelayMs.store (22.0f); fx.reverbBrightness.store (0.45f);  fx.reverbHpfHz.store (220.0f); fx.reverbWidth.store (1.0f);  fx.reverbMix.store (0.22f); break;
        case 4: fx.reverbRoom.store (0.78f); fx.reverbDamp.store (0.58f); fx.reverbPreDelayMs.store (35.0f); fx.reverbBrightness.store (-0.15f); fx.reverbHpfHz.store (130.0f); fx.reverbWidth.store (0.95f); fx.reverbMix.store (0.30f); break;
        case 5: fx.reverbRoom.store (0.40f); fx.reverbDamp.store (0.45f); fx.reverbPreDelayMs.store (14.0f); fx.reverbBrightness.store (0.20f);  fx.reverbHpfHz.store (160.0f); fx.reverbWidth.store (1.0f);  fx.reverbMix.store (0.16f); break;
    }
    fx.reverbOn.store (true);
}

void ProReverbVisual::resetToDefaults()
{
    fx.reverbRoom.store (0.45f); fx.reverbDamp.store (0.50f); fx.reverbPreDelayMs.store (15.0f);
    fx.reverbWidth.store (1.0f); fx.reverbMix.store (0.20f); fx.reverbBrightness.store (0.0f); fx.reverbHpfHz.store (120.0f);
}

void ProReverbVisual::drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const
{
    drawMetricChips (g, header,
        {
            { "ROOM",   juce::String (juce::roundToInt (fx.reverbRoom.load() * 100.0f)) + "%", false },
            { "PRE",    juce::String (juce::roundToInt (fx.reverbPreDelayMs.load())) + " ms", false },
            { "BRIGHT", fmtSigned (fx.reverbBrightness.load() * 100.0f, 0) + "%", std::abs (fx.reverbBrightness.load()) > 0.05f },
            { "MIX",    juce::String (juce::roundToInt (fx.reverbMix.load() * 100.0f)) + "%", fx.reverbMix.load() > 0.01f }
        }, fx.reverbOn.load());
}

juce::Point<float> ProReverbVisual::nodePos (juce::Rectangle<float> area) const noexcept
{
    return { linX (fx.reverbRoom.load(), area.getX(), area.getWidth(), 0.0f, 1.0f),
             linY (fx.reverbMix.load(), area.getY(), area.getHeight(), 0.0f, 1.0f) };
}

void ProReverbVisual::paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const
{
    const auto& t = Theme::p();
    const bool active = fx.reverbOn.load();
    const float room = fx.reverbRoom.load(), damp = fx.reverbDamp.load(), preMs = fx.reverbPreDelayMs.load();
    const float mix = fx.reverbMix.load(), bright = fx.reverbBrightness.load();

    for (const float frac : { 0.2f, 0.4f, 0.6f, 0.8f })
    {
        const float x = area.getX() + area.getWidth() * frac;
        g.setColour (t.line.withAlpha (0.25f));
        g.fillRect (x, area.getY(), 1.0f, area.getHeight());
    }

    const float baseLineY = area.getBottom() - 4.0f;
    const float prePx = (preMs / 100.0f) * area.getWidth() * 0.22f;
    const float startX = area.getX() + prePx;
    const float peakY = baseLineY - mix * (area.getHeight() - 14.0f);
    const float tailSpan = std::max (24.0f, (area.getRight() - startX) * (0.24f + 0.76f * room));
    const float lowRate = 1.9f + 2.5f * (1.0f - room);
    const float hiRate  = lowRate + 4.5f * damp - 1.5f * bright;

    // Draw Early reflections taps + Low-band tail vs High-band damped tail
    for (int tap = 0; tap < 6; ++tap)
    {
        const float tx = area.getX() + (prePx * 0.85f) * ((float) (tap + 1) / 7.0f) + 2.0f;
        const float th = (0.35f + 0.45f * std::sin ((float) tap * 1.3f + 0.6f)) * (baseLineY - peakY);
        g.setColour ((active ? t.accent : t.textFaint).withAlpha (0.35f));
        g.drawLine (tx, baseLineY, tx, baseLineY - th, 1.5f);
    }

    juce::Path lowEnv, lowFill, hiEnv;
    lowFill.startNewSubPath (startX, baseLineY);
    lowEnv.startNewSubPath (startX, baseLineY);
    hiEnv.startNewSubPath (startX, baseLineY);
    constexpr int steps = 64;
    for (int i = 0; i <= steps; ++i)
    {
        const float u = (float) i / (float) steps;
        const float x = startX + u * tailSpan;
        const float yLo = baseLineY - std::exp (-u * lowRate) * (baseLineY - peakY);
        const float yHi = baseLineY - std::exp (-u * std::max (0.8f, hiRate)) * (baseLineY - peakY);
        lowEnv.lineTo (x, yLo);
        lowFill.lineTo (x, yLo);
        hiEnv.lineTo (x, yHi);
    }
    lowFill.lineTo (startX + tailSpan, baseLineY);
    lowFill.closeSubPath();

    g.setColour ((active ? t.accent : t.textFaint).withAlpha (0.16f));
    g.fillPath (lowFill);
    g.setColour ((active ? t.meterLow : t.textFaint).withAlpha (0.55f));
    g.strokePath (hiEnv, juce::PathStrokeType (1.25f));
    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (lowEnv, juce::PathStrokeType (2.0f));

    const auto np = nodePos (area);
    drawNodeDot (g, np, "R", t.accent, active, plotHover, plotDrag);
    if (plotDrag)
        drawTagPill (g, area, np, "Room " + juce::String (juce::roundToInt (room * 100.0f)) + "%   Mix " + juce::String (juce::roundToInt (mix * 100.0f)) + "%");
}

bool ProReverbVisual::handlePlotMouseMove (const juce::MouseEvent& e)
{
    const bool h = e.position.getDistanceFrom (nodePos (plotRect)) < 16.0f;
    if (h == plotHover) return false;
    plotHover = h;
    return true;
}

bool ProReverbVisual::handlePlotMouseDown (const juce::MouseEvent& e)
{
    if (! plotRect.contains (e.position)) return false;
    plotDrag = true;
    return handlePlotMouseDrag (e);
}

bool ProReverbVisual::handlePlotMouseDrag (const juce::MouseEvent& e)
{
    fx.reverbRoom.store (std::clamp (std::round (xToLin (e.position.x, plotRect.getX(), plotRect.getWidth(), 0.0f, 1.0f) * 100.0f) * 0.01f, 0.0f, 1.0f));
    fx.reverbMix.store  (std::clamp (std::round (yToLin (e.position.y, plotRect.getY(), plotRect.getHeight(), 0.0f, 1.0f) * 100.0f) * 0.01f, 0.0f, 1.0f));
    return true;
}

void ProReverbVisual::handlePlotMouseUp (const juce::MouseEvent&) { plotDrag = false; }

bool ProReverbVisual::handlePlotDoubleClick (const juce::MouseEvent&)
{
    pushHistory();
    fx.reverbRoom.store (0.45f);
    fx.reverbMix.store (0.20f);
    return true;
}

//==============================================================================
// ProLimiterVisual (Pro-L 2 style)

ProLimiterVisual::ProLimiterVisual (ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
    : ProSuiteVisual (p, std::move (onEdit)), getGrDb (std::move (grFn))
{
    outHist.fill (-30.0f);
    grHist.fill (0.0f);
    setTooltip ("Drag L to set drive and ceiling. 1:1 Audition plays it at the original loudness, so you hear the change.");

    addPill ({ "DRIVE", &fx.limiterDriveDb, 0.0f, 24.0f, 0.5f, 0.0f, 1.0f, false,
               [] (float v) { return "+" + juce::String (v, 1) + " dB"; }, {} });
    addPill ({ "CEILING", &fx.limiterCeilingDb, -24.0f, -0.1f, 0.1f, -1.0f, 1.0f, false,
               [] (float v) { return juce::String (v, 1) + " dBTP"; }, {} });
    addPill ({ "RELEASE", &fx.limiterReleaseMs, 10.0f, 500.0f, 5.0f, 100.0f, 1.0f, true,
               [] (float v) { return juce::String (juce::roundToInt (v)) + " ms"; }, {} });

    addChip ({ "Style",
               [this] { return juce::String ("Style: ") + styleName (fx.limiterStyle.load()); },
               [this] { return fx.limiterStyle.load() != 0; },
               [this] (juce::Rectangle<int> area)
               {
                   juce::PopupMenu m;
                   const int cur = fx.limiterStyle.load();
                   for (int s = 0; s <= (int) omx::TruePeakLimiter::Style::Dynamic; ++s)
                       m.addItem (s + 1, styleName (s), true, s == cur);
                   m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (area),
                       [safe = juce::Component::SafePointer<ProLimiterVisual> (this)] (int id)
                       {
                           if (safe && id > 0) { safe->pushHistory(); safe->fx.limiterStyle.store (id - 1); safe->notifyChanged(); }
                       });
               }, 116.0f });

    addChip ({ "Audition",
               [] { return "1:1 Audition"; },
               [this] { return fx.limiterAudition.load(); },
               [this] (juce::Rectangle<int>) { fx.limiterAudition.store (! fx.limiterAudition.load()); repaint(); },
               86.0f });
}

ProLimiterVisual::~ProLimiterVisual()
{
    fx.limiterAudition.store (false);
}

const char* ProLimiterVisual::styleName (int st) noexcept
{
    static constexpr const char* kNames[4] { "Transparent", "Punchy", "Modern", "Dynamic" };
    return kNames[std::clamp (st, 0, 3)];
}

ProSuiteVisual::Snapshot ProLimiterVisual::captureState() const
{
    return { fx.limiterDriveDb.load(), fx.limiterCeilingDb.load(), fx.limiterReleaseMs.load(), (float) fx.limiterStyle.load() };
}

void ProLimiterVisual::restoreState (const Snapshot& s)
{
    if (s.size() < 4) return;
    fx.limiterDriveDb.store (s[0]); fx.limiterCeilingDb.store (s[1]);
    fx.limiterReleaseMs.store (s[2]); fx.limiterStyle.store ((int) s[3]);
}

void ProLimiterVisual::buildPresetsMenu (juce::PopupMenu& m)
{
    m.addItem (1, "Default Safety (-1.0 dBTP)");
    m.addSeparator();
    m.addItem (2, "Streaming Target (-1.0 dBTP Modern)");
    m.addItem (3, "Broadcast Loud (+4 dB, -1.0 dBTP)");
    m.addItem (4, "Gentle Transient Guard (+0 dB, -0.3 dBTP)");
}

void ProLimiterVisual::applyPresetId (int id)
{
    switch (id)
    {
        case 1: resetToDefaults(); break;
        case 2: fx.limiterStyle.store ((int) omx::TruePeakLimiter::Style::Modern); fx.limiterDriveDb.store (2.5f); fx.limiterCeilingDb.store (-1.0f); fx.limiterReleaseMs.store (90.0f); break;
        case 3: fx.limiterStyle.store ((int) omx::TruePeakLimiter::Style::Punchy); fx.limiterDriveDb.store (4.5f); fx.limiterCeilingDb.store (-1.0f); fx.limiterReleaseMs.store (70.0f); break;
        case 4: fx.limiterStyle.store ((int) omx::TruePeakLimiter::Style::Transparent); fx.limiterDriveDb.store (0.0f); fx.limiterCeilingDb.store (-0.3f); fx.limiterReleaseMs.store (140.0f); break;
    }
    fx.limiterOn.store (true);
}

void ProLimiterVisual::resetToDefaults()
{
    fx.limiterDriveDb.store (0.0f); fx.limiterCeilingDb.store (-1.0f);
    fx.limiterReleaseMs.store (100.0f); fx.limiterStyle.store (0);
}

void ProLimiterVisual::tickTelemetry()
{
    const bool on = fx.limiterOn.load();
    const float rawOut = on ? std::clamp (fx.limiterOutDb.load (std::memory_order_relaxed), -30.0f, 0.0f) : -30.0f;
    const float rawGr = (on && getGrDb) ? std::clamp (getGrDb(), 0.0f, 24.0f) : 0.0f;
    smoothedOutDb = rawOut > smoothedOutDb ? (smoothedOutDb + 0.65f * (rawOut - smoothedOutDb))
                                           : std::max (-30.0f, smoothedOutDb - 1.5f);
    smoothedGrDb = rawGr > smoothedGrDb ? rawGr : std::max (0.0f, smoothedGrDb * 0.85f);
    outHist[(size_t) histHead] = smoothedOutDb;
    grHist[(size_t) histHead] = smoothedGrDb;
    histHead = (histHead + 1) % 140;
}

void ProLimiterVisual::drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const
{
    drawMetricChips (g, header,
        {
            { "STYLE", styleName (fx.limiterStyle.load()), fx.limiterStyle.load() != 0 },
            { "DRIVE", "+" + juce::String (fx.limiterDriveDb.load(), 1) + " dB", fx.limiterDriveDb.load() > 0.05f },
            { "CEIL",  juce::String (fx.limiterCeilingDb.load(), 1) + " dBTP", false },
            { "GR",    smoothedGrDb < 0.05f ? juce::String ("0.0 dB") : "-" + juce::String (smoothedGrDb, 1) + " dB", smoothedGrDb > 0.2f }
        }, fx.limiterOn.load());
}

void ProLimiterVisual::getSubRects (juce::Rectangle<float> area, juce::Rectangle<float>& xfer,
                                    juce::Rectangle<float>& scope, juce::Rectangle<float>& bar) const noexcept
{
    bar = area.removeFromRight (44.0f);
    area.removeFromRight (8.0f);
    xfer = area.removeFromLeft (std::min (area.getHeight() + 14.0f, area.getWidth() * 0.40f));
    xfer.removeFromBottom (13.0f);
    xfer.removeFromLeft (24.0f);
    area.removeFromLeft (10.0f);
    scope = area.withTrimmedBottom (13.0f);
}

juce::Point<float> ProLimiterVisual::driveNodePos (juce::Rectangle<float> xfer) const noexcept
{
    return { linX (fx.limiterDriveDb.load(), xfer.getX(), xfer.getWidth(), 0.0f, 24.0f),
             linY (fx.limiterCeilingDb.load(), xfer.getY(), xfer.getHeight(), -24.0f, -0.1f) };
}

void ProLimiterVisual::paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const
{
    const auto& t = Theme::p();
    const bool active = fx.limiterOn.load();
    const float drive = fx.limiterDriveDb.load(), ceil = fx.limiterCeilingDb.load();

    juce::Rectangle<float> xfer, scope, bar;
    getSubRects (area, xfer, scope, bar);
    if (xfer.getWidth() < 30.0f || scope.getWidth() < 30.0f) return;

    for (const float db : { -24.0f, -18.0f, -12.0f, -6.0f, 0.0f })
    {
        const float x = linX (db, xfer.getX(), xfer.getWidth(), -30.0f, 0.0f);
        const float y = linY (db, xfer.getY(), xfer.getHeight(), -30.0f, 0.0f);
        g.setColour (t.line.withAlpha (0.28f));
        g.fillRect (x, xfer.getY(), 1.0f, xfer.getHeight());
        g.fillRect (xfer.getX(), y, xfer.getWidth(), 1.0f);
        g.setFont (Theme::mono (9.0f));
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (x - 12.0f, xfer.getBottom() + 1.0f, 24.0f, 11.0f), juce::Justification::centred);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (xfer.getX() - 25.0f, y - 5.0f, 22.0f, 10.0f), juce::Justification::centredRight);
    }

    g.setColour (t.line);
    g.drawLine (xfer.getX(), xfer.getBottom(), xfer.getRight(), xfer.getY(), 1.0f);

    const float cy = linY (ceil, xfer.getY(), xfer.getHeight(), -30.0f, 0.0f);
    g.setColour ((active ? t.accent : t.textFaint).withAlpha (0.45f));
    g.drawLine (xfer.getX(), cy, xfer.getRight(), cy, 1.0f);

    juce::Path p;
    for (int i = 0; i <= 40; ++i)
    {
        const float inDb = -30.0f + 30.0f * (float) i / 40.0f;
        const float outDb = active ? std::min (ceil, inDb + drive) : inDb;
        const float x = linX (inDb, xfer.getX(), xfer.getWidth(), -30.0f, 0.0f);
        const float y = linY (outDb, xfer.getY(), xfer.getHeight(), -30.0f, 0.0f);
        if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
    }
    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (p, juce::PathStrokeType (2.0f));

    const auto np = driveNodePos (xfer);
    drawNodeDot (g, np, "L", t.accent, active, plotHover, plotDrag);

    g.setColour (t.well.withAlpha (0.55f));
    g.fillRoundedRectangle (scope, 4.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (scope.reduced (0.5f), 4.0f, 1.0f);
    const float ceilLineY = linY (ceil, scope.getY(), scope.getHeight(), -30.0f, 0.0f);
    g.setColour (t.meterHigh.withAlpha (0.55f));
    g.drawLine (scope.getX(), ceilLineY, scope.getRight(), ceilLineY, 1.0f);

    g.saveState();
    g.reduceClipRegion (scope.toNearestInt());
    drawScrollingTrace (g, scope, outHist, grHist, histHead, -30.0f, 0.0f, t.meterLow, t.meterHigh, true);
    g.restoreState();
    g.setFont (Theme::ui (8.5f, true));
    g.setColour (t.textFaint);
    g.drawText ("OUTPUT TRUE-PEAK & LIMITER GR", scope.withTop (scope.getBottom() + 1.0f).withHeight (11.0f),
                juce::Justification::centredLeft);

    drawRightVerticalMeter (g, bar, "GR", smoothedGrDb, 0.0f, 24.0f, t.meterHigh, true,
                            smoothedGrDb < 0.05f ? juce::String ("0.0") : "-" + juce::String (smoothedGrDb, 1));

    if (plotDrag)
        drawTagPill (g, xfer, np, "+" + juce::String (drive, 1) + " dB   " + juce::String (ceil, 1) + " dBTP");
}

bool ProLimiterVisual::handlePlotMouseMove (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xf, sc, b;
    getSubRects (plotRect, xf, sc, b);
    const bool h = e.position.getDistanceFrom (driveNodePos (xf)) < 16.0f;
    if (h == plotHover) return false;
    plotHover = h;
    return true;
}

bool ProLimiterVisual::handlePlotMouseDown (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xf, sc, b;
    getSubRects (plotRect, xf, sc, b);
    if (! xf.expanded (8.0f).contains (e.position)) return false;
    plotDrag = true;
    return handlePlotMouseDrag (e);
}

bool ProLimiterVisual::handlePlotMouseDrag (const juce::MouseEvent& e)
{
    juce::Rectangle<float> xf, sc, b;
    getSubRects (plotRect, xf, sc, b);
    fx.limiterDriveDb.store (std::clamp (std::round (xToLin (e.position.x, xf.getX(), xf.getWidth(), 0.0f, 24.0f) * 2.0f) * 0.5f, 0.0f, 24.0f));
    fx.limiterCeilingDb.store (std::clamp (std::round (yToLin (e.position.y, xf.getY(), xf.getHeight(), -24.0f, -0.1f) * 10.0f) * 0.1f, -24.0f, -0.1f));
    return true;
}

void ProLimiterVisual::handlePlotMouseUp (const juce::MouseEvent&) { plotDrag = false; }

bool ProLimiterVisual::handlePlotDoubleClick (const juce::MouseEvent&)
{
    pushHistory();
    fx.limiterDriveDb.store (0.0f);
    fx.limiterCeilingDb.store (-1.0f);
    return true;
}

//==============================================================================
// ProDenoiseVisual

ProDenoiseVisual::ProDenoiseVisual (ProcessingParams& p, std::function<void()> onEdit)
    : ProSuiteVisual (p, std::move (onEdit))
{
    voiceHist.fill (0.0f);
    setTooltip ("Shows how sure it is that someone is speaking. Drag the Suppression bar to set how much noise it removes.");

    addPill ({ "SUPPRESSION", &fx.denoiseAmount, 0.0f, 1.0f, 0.01f, 1.0f, 100.0f, false,
               [] (float v) { return juce::String (juce::roundToInt (v * 100.0f)) + "%"; }, {} });
}

ProSuiteVisual::Snapshot ProDenoiseVisual::captureState() const { return { fx.denoiseAmount.load() }; }
void ProDenoiseVisual::restoreState (const Snapshot& s) { if (! s.empty()) fx.denoiseAmount.store (s[0]); }

void ProDenoiseVisual::buildPresetsMenu (juce::PopupMenu& m)
{
    m.addItem (1, "Full Clean (100%)");
    m.addItem (2, "Natural Ambience (75%)");
    m.addItem (3, "Subtle Room De-Hum (45%)");
}

void ProDenoiseVisual::applyPresetId (int id)
{
    fx.denoiseAmount.store (id == 2 ? 0.75f : id == 3 ? 0.45f : 1.0f);
    fx.denoiseOn.store (true);
}

void ProDenoiseVisual::resetToDefaults() { fx.denoiseAmount.store (1.0f); }

void ProDenoiseVisual::tickTelemetry()
{
    const float vp = fx.denoiseOn.load() && ! fx.denoiseUnavailable.load()
        ? std::clamp (fx.voiceProbability.load(), 0.0f, 1.0f) : 0.0f;
    voiceHist[(size_t) histHead] = vp;
    histHead = (histHead + 1) % 140;
}

void ProDenoiseVisual::drawOverviewItems (juce::Graphics& g, juce::Rectangle<float> header) const
{
    const bool unavail = fx.denoiseUnavailable.load(), loading = fx.denoiseLoading.load();
    const bool dfn = fx.denoiseModel.load() != (int) omx::Denoiser::Model::RNNoise;
    const bool active = fx.denoiseOn.load() && ! unavail;
    const int vp = juce::roundToInt (fx.voiceProbability.load() * 100.0f);
    drawMetricChips (g, header,
        {
            { "MODEL", unavail ? (dfn ? "NO MODEL" : "ERR") : loading ? "LOADING" : dfn ? "DFN3" : "RNNoise", ! unavail && ! loading },
            { "AMT",   juce::String (juce::roundToInt (fx.denoiseAmount.load() * 100.0f)) + "%", active },
            { "VOICE", active ? (juce::String (vp) + "%") : "--", active && vp >= 40 },
            { "LAT",   juce::String (fx.denoiseLatencyMs.load()) + " ms", false }
        }, active);
}

void ProDenoiseVisual::paintPlot (juce::Graphics& g, juce::Rectangle<float> area) const
{
    const auto& t = Theme::p();
    const bool active = fx.denoiseOn.load() && ! fx.denoiseUnavailable.load();
    const float amt = fx.denoiseAmount.load();

    auto amtLane = area.removeFromRight (46.0f);
    area.removeFromRight (8.0f);
    drawRightVerticalMeter (g, amtLane, "AMT", amt * 100.0f, 0.0f, 100.0f, t.accent, false,
                            juce::String (juce::roundToInt (amt * 100.0f)) + "%");

    area.removeFromBottom (13.0f);
    for (const float m : { 0.25f, 0.50f, 0.75f })
    {
        const float y = area.getBottom() - m * area.getHeight();
        g.setColour (t.line.withAlpha (m == 0.50f ? 0.45f : 0.25f));
        g.fillRect (area.getX(), y, area.getWidth(), 1.0f);
    }

    juce::Path curve, fill;
    for (int i = 0; i < 140; ++i)
    {
        const int idx = (histHead + i) % 140;
        const float x = area.getX() + ((float) i / 139.0f) * area.getWidth();
        const float y = area.getBottom() - voiceHist[(size_t) idx] * area.getHeight();
        if (i == 0) { fill.startNewSubPath (x, area.getBottom()); fill.lineTo (x, y); curve.startNewSubPath (x, y); }
        else        { fill.lineTo (x, y); curve.lineTo (x, y); }
    }
    fill.lineTo (area.getRight(), area.getBottom());
    fill.closeSubPath();
    g.setColour ((active ? t.meterLow : t.textFaint).withAlpha (0.22f));
    g.fillPath (fill);
    g.setColour (active ? t.meterLow : t.textFaint);
    g.strokePath (curve, juce::PathStrokeType (1.8f));

    g.setFont (Theme::ui (8.5f, true));
    g.setColour (t.textFaint);
    g.drawText ("NEURAL VOICE ACTIVITY PROBABILITY", area.withTop (area.getBottom() + 1.0f).withHeight (11.0f),
                juce::Justification::centredLeft);
}

bool ProDenoiseVisual::handlePlotMouseDown (const juce::MouseEvent& e)
{
    dragAmt = true;
    return handlePlotMouseDrag (e);
}

bool ProDenoiseVisual::handlePlotMouseDrag (const juce::MouseEvent& e)
{
    if (! dragAmt) return false;
    const float amt = std::clamp (yToLin (e.position.y, plotRect.getY() + 12.0f, plotRect.getHeight() - 24.0f, 0.0f, 1.0f), 0.0f, 1.0f);
    fx.denoiseAmount.store (std::round (amt * 100.0f) * 0.01f);
    return true;
}

void ProDenoiseVisual::handlePlotMouseUp (const juce::MouseEvent&) { dragAmt = false; }

bool ProDenoiseVisual::handlePlotDoubleClick (const juce::MouseEvent&)
{
    pushHistory();
    fx.denoiseAmount.store (1.0f);
    return true;
}
