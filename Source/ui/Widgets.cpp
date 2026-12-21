#include "ui/Widgets.h"
#include "ui/DeskEvents.h"
#include "ui/Theme.h"
#include "ui/OpenMixLookAndFeel.h"
#include "app/AppSettings.h"

void makeLamp (juce::TextButton& b, const char* kind)
{
    b.getProperties().set ("lamp", kind);
    b.setClickingTogglesState (std::strcmp (kind, "key") != 0);
    makeClickable (b);
}

void makeButtonVariant (juce::Button& b, const char* variant)
{
    b.getProperties().set ("variant", variant);
    makeClickable (b);
}

void makeClickable (juce::Component& c)
{
    c.setMouseCursor (juce::MouseCursor::PointingHandCursor);

    // Focus rings are for keyboard users: a mouse click shouldn't leave one behind.
    c.setMouseClickGrabsKeyboardFocus (false);
}

#if JUCE_WINDOWS
// Eyedropper: read one screen pixel. Declared here to keep <windows.h> out of this file.
 #pragma comment (lib, "gdi32.lib")
extern "C" __declspec (dllimport) void* __stdcall GetDC (void* hwnd);
extern "C" __declspec (dllimport) int __stdcall ReleaseDC (void* hwnd, void* hdc);
extern "C" __declspec (dllimport) unsigned long __stdcall GetPixel (void* hdc, int x, int y);
extern "C" __declspec (dllimport) int __stdcall GetCursorPos (void* point);
#endif

// The colour under the mouse pointer anywhere on screen (physical pixels, any monitor).
static std::optional<juce::Colour> screenColourUnderCursor()
{
   #if JUCE_WINDOWS
    struct { long x, y; } pt {};
    if (GetCursorPos (&pt) == 0)
        return std::nullopt;
    auto* dc = GetDC (nullptr);
    if (dc == nullptr)
        return std::nullopt;
    const auto c = GetPixel (dc, (int) pt.x, (int) pt.y);   // COLORREF 0x00BBGGRR
    ReleaseDC (nullptr, dc);
    if (c == 0xffffffffUL)                                   // CLR_INVALID
        return std::nullopt;
    return juce::Colour ((juce::uint8) (c & 0xff), (juce::uint8) ((c >> 8) & 0xff), (juce::uint8) ((c >> 16) & 0xff));
   #else
    return std::nullopt;
   #endif
}

//==============================================================================
// Custom value pop-over & colour selector pop-over

namespace
{
    class CustomValuePopupComponent final : public juce::Component
    {
    public:
        CustomValuePopupComponent (juce::String heading, juce::String initial, juce::String hint,
                                   std::function<void (const juce::String&)> applyFn,
                                   std::function<void()> resetFn)
            : title (std::move (heading)), rangeHint (std::move (hint)),
              onApply (std::move (applyFn)), onReset (std::move (resetFn))
        {
            setTitle (title.isNotEmpty() ? title : juce::String ("Set custom value"));

            editor.setFont (Theme::mono (12.5f));
            editor.setIndents (7, 4);
            editor.setText (initial, false);
            editor.setSelectAllWhenFocused (true);
            editor.setTitle (title.isNotEmpty() ? title : juce::String ("Value"));
            editor.onReturnKey = [this] { commit(); };
            editor.onEscapeKey = [this] { closeCallout(); };
            addAndMakeVisible (editor);

            makeButtonVariant (setButton, "primary");
            setButton.onClick = [this] { commit(); };
            addAndMakeVisible (setButton);

            if (onReset != nullptr)
            {
                makeButtonVariant (resetButton, "subtle");
                resetButton.onClick = [this]
                {
                    auto fn = onReset;
                    closeCallout();
                    if (fn) fn();
                };
                addAndMakeVisible (resetButton);
            }

            setSize (onReset != nullptr ? 248 : 208, 72);

            juce::Component::SafePointer<CustomValuePopupComponent> safe (this);
            juce::MessageManager::callAsync ([safe]
            {
                if (safe != nullptr)
                {
                    safe->editor.grabKeyboardFocus();
                    safe->editor.selectAll();
                }
            });
        }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.setFont (Theme::ui (12.0f, true));
            g.setColour (t.text);
            g.drawText (title, titleArea, juce::Justification::centredLeft, true);

            if (rangeHint.isNotEmpty() && ! hintArea.isEmpty())
            {
                g.setFont (Theme::mono (10.5f));
                g.setColour (t.textFaint);
                g.drawText (rangeHint, hintArea, juce::Justification::centredRight, true);
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (10, 8);
            auto top = r.removeFromTop (18);
            if (rangeHint.isNotEmpty())
            {
                const int hw = juce::jmin (top.getWidth() / 2,
                                           juce::GlyphArrangement::getStringWidthInt (Theme::mono (10.5f), rangeHint) + 6);
                hintArea = top.removeFromRight (hw);
            }
            titleArea = top;

            r.removeFromTop (6);
            auto row = r.removeFromTop (28);
            if (onReset != nullptr)
            {
                resetButton.setBounds (row.removeFromRight (48));
                row.removeFromRight (5);
            }
            setButton.setBounds (row.removeFromRight (44));
            row.removeFromRight (6);
            editor.setBounds (row);
        }

    private:
        void closeCallout()
        {
            if (auto* cb = findParentComponentOfClass<juce::CallOutBox>())
                cb->dismiss();
        }

        void commit()
        {
            const auto txt = editor.getText().trim();
            auto fn = onApply;
            closeCallout();
            if (txt.isNotEmpty() && fn)
                fn (txt);
        }

        juce::String title, rangeHint;
        std::function<void (const juce::String&)> onApply;
        std::function<void()> onReset;
        juce::TextEditor editor;
        juce::TextButton setButton { "Set" }, resetButton { "Reset" };
        juce::Rectangle<int> titleArea, hintArea;
    };

    // Full-screen, almost invisible layer while the eyedropper is active: the swatch beside the
    // pointer shows the colour under it, a click takes it, Escape or right-click cancels.
    class ScreenColourPicker final : public juce::Component, private juce::Timer
    {
    public:
        explicit ScreenColourPicker (std::function<void (juce::Colour)> pickedFn) : onPicked (std::move (pickedFn))
        {
            setOpaque (false);
            setWantsKeyboardFocus (true);
            setMouseCursor (juce::MouseCursor::CrosshairCursor);
            setBounds (juce::Desktop::getInstance().getDisplays().getTotalBounds (true));
            addToDesktop (juce::ComponentPeer::windowIsTemporary);
            setAlwaysOnTop (true);
            setVisible (true);
            enterModalState (true);
            grabKeyboardFocus();
            startTimerHz (30);
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour ((juce::uint8) 0, (juce::uint8) 0, (juce::uint8) 0, (juce::uint8) 2));   // alpha 0 would let clicks through
            if (! current.has_value())
                return;
            const auto& t = Theme::p();
            const auto box = juce::Rectangle<float> (128.0f, 40.0f).withPosition (mouse.toFloat() + juce::Point<float> (18.0f, 18.0f));
            g.setColour (t.panel);
            g.fillRoundedRectangle (box, 6.0f);
            g.setColour (t.controlEdge);
            g.drawRoundedRectangle (box.reduced (0.5f), 6.0f, 1.0f);
            const auto sw = box.reduced (6.0f).removeFromLeft (28.0f);
            g.setColour (*current);
            g.fillRoundedRectangle (sw, 4.0f);
            g.setColour (t.text);
            g.setFont (Theme::mono (12.0f));
            g.drawText ("#" + current->toDisplayString (false).toUpperCase(), box.reduced (6.0f).withTrimmedLeft (36.0f),
                        juce::Justification::centredLeft);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            const auto picked = screenColourUnderCursor();
            auto fn = onPicked;
            close();
            if (! e.mods.isPopupMenu() && picked.has_value() && fn)
                fn (*picked);
        }

        bool keyPressed (const juce::KeyPress& k) override
        {
            if (k == juce::KeyPress::escapeKey)
                close();
            return true;
        }

        void inputAttemptWhenModal() override { close(); }

    private:
        void timerCallback() override
        {
            mouse = getMouseXYRelative();
            current = screenColourUnderCursor();
            repaint();
        }

        void close()
        {
            stopTimer();
            exitModalState (0);
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<juce::Component> (this)]
            {
                delete safe.getComponent();
            });
            setVisible (false);
        }

        std::function<void (juce::Colour)> onPicked;
        std::optional<juce::Colour> current;
        juce::Point<int> mouse;
    };

    class ColourPickerPopupComponent final : public juce::Component, private juce::ChangeListener
    {
    public:
        ColourPickerPopupComponent (juce::Colour initial, std::function<void (juce::Colour)> callback)
            : onPick (std::move (callback)),
              selector (juce::ColourSelector::showColourAtTop
                      | juce::ColourSelector::showSliders
                      | juce::ColourSelector::showColourspace, 4, 6)
        {
            selector.setCurrentColour (initial.withAlpha ((juce::uint8) 0xff), juce::dontSendNotification);
            selector.setColour (juce::ColourSelector::backgroundColourId, Theme::p().panel);
            selector.setColour (juce::ColourSelector::labelTextColourId, Theme::p().text);
            selector.addChangeListener (this);
            addAndMakeVisible (selector);

            eyedropper.setTooltip ("Pick a colour from anywhere on screen. Click to take it, Esc to cancel.");
            makeClickable (eyedropper);
            eyedropper.onClick = [this]
            {
                juce::Component::SafePointer<ColourPickerPopupComponent> safe (this);
                new ScreenColourPicker ([safe] (juce::Colour c)   // deletes itself when done
                {
                    if (safe != nullptr)
                        safe->selector.setCurrentColour (c, juce::sendNotificationSync);
                });
            };
            addAndMakeVisible (eyedropper);
            setSize (256, 306);
        }

        ~ColourPickerPopupComponent() override
        {
            selector.removeChangeListener (this);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (4);
            eyedropper.setBounds (r.removeFromBottom (28));
            r.removeFromBottom (4);
            selector.setBounds (r);
        }

    private:
        void changeListenerCallback (juce::ChangeBroadcaster*) override
        {
            if (onPick)
                onPick (selector.getCurrentColour().withAlpha ((juce::uint8) 0xff));
        }

        std::function<void (juce::Colour)> onPick;
        juce::ColourSelector selector;
        juce::TextButton eyedropper { "Pick from screen" };
    };

    // Every name-plate icon in a grid with a search box. Hover names the icon, a click picks it.
    // Arrow keys move an outline through the grid while typing; Enter picks the outlined icon.
    class IconBrowserComponent final : public juce::Component, private juce::KeyListener
    {
    public:
        IconBrowserComponent (int currentIcon, std::function<void (int)> callback)
            : current (currentIcon), onPick (std::move (callback))
        {
            search.setTextToShowWhenEmpty ("Search icons", Theme::p().textFaint);
            search.setFont (Theme::ui (12.5f));
            search.setJustification (juce::Justification::centredLeft);
            search.setIndents (8, 0);
            search.setTitle ("Search icons");
            search.onTextChange = [this] { filter(); };
            search.onReturnKey = [this] { if (juce::isPositiveAndBelow (cursor, (int) shown.size())) pick (shown[(size_t) cursor]); };
            search.addKeyListener (this);
            addAndMakeVisible (search);
            filter();
            setSize (pad * 2 + cols * cell, pad + 28 + pad + rows() * cell + pad + 18 + pad);
        }

        void visibilityChanged() override
        {
            if (isShowing())
                search.grabKeyboardFocus();
        }

        void resized() override { search.setBounds (pad, pad, getWidth() - pad * 2, 28); }

        // Arrow keys work with the browser itself focused too, not only from the search box.
        bool keyPressed (const juce::KeyPress& key) override { return keyPressed (key, &search); }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            for (size_t k = 0; k < shown.size(); ++k)
            {
                const int icon = shown[k];
                const auto r = cellBounds ((int) k).toFloat().reduced (3.0f);
                const bool sel = icon == current, hov = icon == hovered || (int) k == cursor;
                g.setColour (hov ? t.raised.brighter (t.dark ? 0.12f : 0.0f) : t.raised.withAlpha (0.55f));
                g.fillRoundedRectangle (r, 5.0f);
                if (sel)
                {
                    g.setColour (t.accent);
                    g.drawRoundedRectangle (r.reduced (0.75f), 5.0f, 1.6f);
                }
                if ((int) k == cursor && ! sel)
                {
                    g.setColour (t.textDim);
                    g.drawRoundedRectangle (r.reduced (0.75f), 5.0f, 1.2f);
                }
                if (icon == 0)   // "None": an empty circle with a slash
                {
                    const auto c = r.reduced (10.0f);
                    g.setColour (t.textFaint);
                    g.drawEllipse (c, 1.3f);
                    g.drawLine (c.getX() + 2.0f, c.getBottom() - 2.0f, c.getRight() - 2.0f, c.getY() + 2.0f, 1.3f);
                }
                else
                {
                    StripIcons::draw (g, icon, r.reduced (8.0f), sel ? t.accent : t.text);
                }
            }

            const auto footer = juce::Rectangle<int> (pad, getHeight() - pad - 18, getWidth() - pad * 2, 18);
            g.setFont (Theme::ui (11.5f));
            g.setColour (t.textDim);
            if (shown.empty())
                g.drawText ("No icon matches \"" + search.getText() + "\"", footer, juce::Justification::centredLeft, true);
            else
                g.drawText (StripIcons::name (hovered >= 0 ? hovered
                                              : juce::isPositiveAndBelow (cursor, (int) shown.size()) ? shown[(size_t) cursor] : current),
                            footer, juce::Justification::centredLeft, true);
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            const int next = iconAt (e.getPosition());
            if (next != hovered)
            {
                hovered = next;
                setMouseCursor (next >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
                repaint();
            }
        }

        void mouseExit (const juce::MouseEvent&) override { hovered = -1; repaint(); }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (const int icon = iconAt (e.getPosition()); icon >= 0)
                pick (icon);
        }

    private:
        static constexpr int cols = 6, cell = 42, pad = 8;
        static int rows() { return (StripIcons::count + cols - 1) / cols; }

        juce::Rectangle<int> cellBounds (int k) const
        {
            return { pad + (k % cols) * cell, pad + 28 + pad + (k / cols) * cell, cell, cell };
        }

        int iconAt (juce::Point<int> p) const
        {
            for (size_t k = 0; k < shown.size(); ++k)
                if (cellBounds ((int) k).contains (p))
                    return shown[k];
            return -1;
        }

        bool keyPressed (const juce::KeyPress& key, juce::Component*) override
        {
            const int step = key == juce::KeyPress::leftKey ? -1 : key == juce::KeyPress::rightKey ? 1
                           : key == juce::KeyPress::upKey ? -cols : key == juce::KeyPress::downKey ? cols : 0;
            if (step == 0 || shown.empty())
                return false;
            const int next = cursor + step;
            if (juce::isPositiveAndBelow (next, (int) shown.size()))
                cursor = next;
            else if (std::abs (step) == 1)   // up/down past the edge stays in its column
                cursor = juce::jlimit (0, (int) shown.size() - 1, next);
            hovered = -1;
            repaint();
            return true;
        }

        void filter()
        {
            const auto q = search.getText().trim();
            shown.clear();
            for (int i = 0; i < StripIcons::count; ++i)
                if (q.isEmpty() || juce::String (StripIcons::name (i)).containsIgnoreCase (q))
                    shown.push_back (i);
            hovered = -1;
            const auto it = std::find (shown.begin(), shown.end(), current);
            cursor = shown.empty() ? -1 : q.isEmpty() && it != shown.end() ? (int) (it - shown.begin()) : 0;
            repaint();
        }

        void pick (int icon)
        {
            current = icon;
            if (onPick)
                onPick (icon);
            if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
                box->dismiss();
        }

        int current, hovered = -1, cursor = -1;   // cursor: index into shown
        std::function<void (int)> onPick;
        std::vector<int> shown;
        juce::TextEditor search;
    };
}

// A call-out that ignores clicks for a moment after it opens, so the second click of the
// double-click that opened it (from a menu row) doesn't close it straight away.
static void launchGraceCallOut (std::unique_ptr<juce::Component> content, juce::Rectangle<int> screenArea)
{
    struct GraceCallOut final : juce::CallOutBox
    {
        GraceCallOut (std::unique_ptr<juce::Component> c, juce::Rectangle<int> area)
            : juce::CallOutBox (*c, area, nullptr), owned (std::move (c))
        {
            foregroundCheck.startTimer (200);
        }
        void inputAttemptWhenModal() override
        {
            if (juce::Time::getMillisecondCounter() - opened > (juce::uint32) juce::MouseEvent::getDoubleClickTimeout())
                juce::CallOutBox::inputAttemptWhenModal();
        }
        juce::TimedCallback foregroundCheck { [this] { if (! juce::Process::isForegroundProcess()) dismiss(); } };
        std::unique_ptr<juce::Component> owned;
        const juce::uint32 opened = juce::Time::getMillisecondCounter();
    };

    auto* box = new GraceCallOut (std::move (content), screenArea);
    box->setVisible (true);
    box->enterModalState (true, nullptr, true);
}

std::unique_ptr<juce::Component> makeIconBrowser (int currentIcon, std::function<void (int)> onIconPicked)
{
    return std::make_unique<IconBrowserComponent> (currentIcon, std::move (onIconPicked));
}

void showIconBrowserPopup (juce::Component& anchor, int currentIcon, std::function<void (int)> onIconPicked)
{
    launchGraceCallOut (makeIconBrowser (currentIcon, std::move (onIconPicked)), anchor.getScreenBounds());
}

void showCustomValuePopup (juce::Component* anchor,
                           juce::Rectangle<int> targetScreenBounds,
                           const juce::String& title,
                           const juce::String& initialText,
                           const juce::String& rangeHint,
                           std::function<void (const juce::String&)> onApply,
                           std::function<void()> onReset)
{
    if (targetScreenBounds.isEmpty() && anchor != nullptr)
        targetScreenBounds = anchor->getScreenBounds();

    auto popup = std::make_unique<CustomValuePopupComponent> (title, initialText, rangeHint,
                                                              std::move (onApply), std::move (onReset));
    juce::CallOutBox::launchAsynchronously (std::move (popup), targetScreenBounds, nullptr);
}

void showColourPickerPopup (juce::Component& anchor,
                            juce::Colour initialColour,
                            std::function<void (juce::Colour)> onColourChanged)
{
    launchGraceCallOut (std::make_unique<ColourPickerPopupComponent> (initialColour, std::move (onColourChanged)),
                        anchor.getScreenBounds());
}

std::unique_ptr<juce::Drawable> makeColourSwatchDrawable (juce::Colour colour)
{
    juce::Image img (juce::Image::ARGB, 28, 28, true);
    {
        juce::Graphics g (img);
        g.addTransform (juce::AffineTransform::scale (2.0f));
        const juce::Rectangle<float> box (1.0f, 1.0f, 12.0f, 12.0f);
        g.setColour (colour.withAlpha (1.0f));
        g.fillRoundedRectangle (box, 3.0f);
        g.setColour (juce::Colours::white.withAlpha (0.20f));
        g.drawRoundedRectangle (box.reduced (1.0f), 2.2f, 0.75f);
        g.setColour (colour.darker (0.50f).withAlpha (0.90f));
        g.drawRoundedRectangle (box.reduced (0.35f), 3.0f, 0.85f);
    }
    auto d = std::make_unique<juce::DrawableImage>();
    d->setImage (img);
    return d;
}

//==============================================================================
// LevelMeter

LevelMeter::LevelMeter (std::atomic<float>& l, std::atomic<float>& r,
                        std::atomic<float>& rmsL_, std::atomic<float>& rmsR_)
    : peakL (l), peakR (r), rmsL (rmsL_), rmsR (rmsR_)
{
    setWantsKeyboardFocus (true);
    makeClickable (*this);
    setTitle ("Level meter");
    setTooltip ("Peak meter with RMS inside it. The top lamp latches red when the signal clips; click it or press Enter to reset.");
}

static float meterProportion (float db) noexcept
{
    return std::pow (juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f), 1.6f);   // -60 .. +6 dB
}

void LevelMeter::update (Channel& c, float peak, float rms)
{
    c.level = juce::jmax (peak, c.level * 0.82f);
    if (c.level < 1.0e-4f) c.level = 0.0f;
    c.rms = juce::jmax (rms, c.rms * 0.92f);   // RMS decays slower than peak: it reads sustained level
    if (c.rms < 1.0e-4f) c.rms = 0.0f;

    const int holdMode = AppSettings::get().meterPeakHoldMode();
    if (holdMode == 0)
    {
        c.hold = peak;
        c.holdFrames = 0;
    }
    else if (peak >= c.hold)
    {
        c.hold = peak;
        c.holdFrames = holdMode == 2 ? 120 : 45;
    }
    else if (holdMode != 3 && --c.holdFrames <= 0)
    {
        c.hold *= 0.9f;
        if (c.hold < 1.0e-4f) c.hold = 0.0f;
    }

    if (peak >= 1.0f && ! clipped)
    {
        clipped = true;
        clipAtMs = juce::Time::getMillisecondCounter();
    }
}

void LevelMeter::tick()
{
    const auto oldLeft = left, oldRight = right;
    update (left, peakL.exchange (0.0f), rmsL.load());
    update (right, peakR.exchange (0.0f), rmsR.load());

    const bool flashing = clipped && juce::Time::getMillisecondCounter() - clipAtMs < 900;
    if (clipped != lastClipped || flashing || lastFlashing)
        repaint (0, 0, getWidth(), juce::jmax (10, getHeight() / 4 + 1));
    lastFlashing = flashing;
    lastClipped = clipped;

    // Include both ends of moving peak/hold/RMS bars, padded for LED
    // rounding. A clip flash only invalidates the top of the meter.
    const auto dirty = [this] (int x, const Channel& was, const Channel& now)
    {
        int top = getHeight(), bottom = 0;
        auto mark = [&] (float a, float b)
        {
            if (a == b) return;
            for (auto value : { a, b })
            {
                const auto p = meterProportion (juce::Decibels::gainToDecibels (value, -60.0f));
                const int y = getHeight() - 2 - juce::roundToInt (p * (getHeight() - 13));
                top = juce::jmin (top, y - 8);
                bottom = juce::jmax (bottom, y + 8);
            }
        };
        mark (was.level, now.level);
        mark (was.hold, now.hold);
        mark (was.rms, now.rms);
        if (top < bottom) repaint (x, top, (getWidth() + 1) / 2, bottom - top);
    };
    dirty (0, oldLeft, left);
    dirty (getWidth() / 2, oldRight, right);
}

float LevelMeter::getPeakHoldDb() const
{
    return juce::Decibels::gainToDecibels (juce::jmax (left.hold, right.hold), -100.0f);
}

float LevelMeter::getRmsDb() const
{
    return juce::Decibels::gainToDecibels (juce::jmax (left.rms, right.rms), -100.0f);
}

bool LevelMeter::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::returnKey || k == juce::KeyPress::spaceKey)
    {
        resetClip();
        return true;
    }
    return false;
}

void LevelMeter::drawLadder (juce::Graphics& g, juce::Rectangle<float> r, const Channel& c)
{
    const auto& t = Theme::p();
    const float segH = 3.0f, gap = 1.0f;
    const int numSegs = juce::jmax (1, (int) ((r.getHeight() + gap) / (segH + gap)));
    const float litProp = meterProportion (juce::Decibels::gainToDecibels (c.level, -60.0f));
    const float holdProp = meterProportion (juce::Decibels::gainToDecibels (c.hold, -60.0f));
    const int holdSeg = c.hold > 0.001f ? (int) (holdProp * (float) numSegs) : -1;

    // Precompute static segment thresholds and colours for the most recent numSegs + theme.
    struct SegInfo { float prop; uint8_t zone; };
    static int cachedNumSegs = -1;
    static std::vector<SegInfo> cachedSegs;
    if (cachedNumSegs != numSegs)
    {
        cachedNumSegs = numSegs;
        cachedSegs.resize ((size_t) numSegs);
        for (int i = 0; i < numSegs; ++i)
        {
            const float prop = (float) (i + 1) / (float) numSegs;
            const float db = -60.0f + 66.0f * std::pow (prop, 1.0f / 1.6f);
            cachedSegs[(size_t) i] = { prop, (uint8_t) (db > -0.5f ? 2 : db > -9.0f ? 1 : 0) };
        }
    }

    const auto clip = g.getClipBounds();
    for (int i = 0; i < numSegs; ++i)
    {
        const float y = r.getBottom() - (float) (i + 1) * (segH + gap) + gap;
        if (y > clip.getBottom()) continue;
        if (y + segH < clip.getY()) break;
        const auto& seg = cachedSegs[(size_t) i];
        const auto colour = seg.zone == 2 ? t.meterHigh : seg.zone == 1 ? t.meterMid : t.meterLow;
        const bool lit = seg.prop <= litProp || i == holdSeg;

        g.setColour (lit ? colour : colour.withAlpha (0.06f));   // unlit LEDs stay a faint ghost so the level reads first
        g.fillRect (r.getX(), y, r.getWidth(), segH);
    }

    // RMS: a solid bar down the middle of the ladder, so peak (segments) and
    // RMS (bar) read at a glance. It sits below the peak, as it should.
    if (c.rms > 0.001f)
    {
        const float rmsProp = meterProportion (juce::Decibels::gainToDecibels (c.rms, -60.0f));
        const float h = rmsProp * r.getHeight();
        const float barW = juce::jmin (5.0f, r.getWidth() * 0.4f);
        g.setColour (t.meterLow);
        g.fillRect (r.getCentreX() - barW * 0.5f, r.getBottom() - h, barW, h);
    }
}

void LevelMeter::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    auto area = getLocalBounds().toFloat();

    g.setColour (t.meterWell);
    g.fillRoundedRectangle (area, 2.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (area.reduced (0.5f), 2.0f, 1.0f);
    area.reduce (2.0f, 2.0f);

    // Clip lamp
    auto lamp = area.removeFromTop (6.0f);
    g.setColour (clipped ? t.meterHigh : t.meterHigh.withAlpha (0.15f));
    g.fillRect (lamp);
    if (const auto since = juce::Time::getMillisecondCounter() - clipAtMs; clipped && since < 900)
    {
        // Just clipped: the lamp pulses and the top of the meter blushes red, then settles.
        const float a = 1.0f - (float) since / 900.0f;
        g.setColour (t.meterHigh.withAlpha (0.35f * a));
        g.fillRect (getLocalBounds().toFloat().removeFromTop (getHeight() * 0.25f));
        g.setColour (juce::Colours::white.withAlpha (0.5f * a));
        g.fillRect (lamp);
    }
    area.removeFromTop (3.0f);

    const float w = (area.getWidth() - 2.0f) / 2.0f;
    drawLadder (g, area.removeFromLeft (w), left);
    area.removeFromLeft (2.0f);
    drawLadder (g, area, right);

    if (hasKeyboardFocus (false))
        Theme::drawFocusRing (g, getLocalBounds().toFloat(), 2.0f);
}

//==============================================================================
// DbSlider

bool DbSlider::keyPressed (const juce::KeyPress& k)
{
    if (! isEnabled()) return false;
    const bool fine = k.getModifiers().isShiftDown();
    double delta = 0.0;

    if (k.isKeyCode (juce::KeyPress::upKey) || k.isKeyCode (juce::KeyPress::rightKey))         delta = fine ? keyStep * 0.1 : keyStep;
    else if (k.isKeyCode (juce::KeyPress::downKey) || k.isKeyCode (juce::KeyPress::leftKey))   delta = fine ? -keyStep * 0.1 : -keyStep;
    else if (k.isKeyCode (juce::KeyPress::pageUpKey))                                          delta = pageStep;
    else if (k.isKeyCode (juce::KeyPress::pageDownKey))                                        delta = -pageStep;
    else if (k.isKeyCode (juce::KeyPress::homeKey))
    {
        setValue (homeValue, juce::sendNotificationSync);
        return true;
    }
    else
        return juce::Slider::keyPressed (k);

    setValue (getValue() + delta, juce::sendNotificationSync);
    return true;
}

void DbSlider::startedDragging()  { valueChanged(); }
void DbSlider::stoppedDragging()  { if (DeskEvents::valueBubble) DeskEvents::valueBubble (*this, {}); }
void DbSlider::valueChanged()
{
    if (DeskEvents::valueBubble && isMouseButtonDown())
        DeskEvents::valueBubble (*this, getTextFromValue (getValue()).trim());
}

void DbSlider::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        if (isEnabled())
            showCustomValueEditor();
        return;
    }
    juce::Slider::mouseDown (e);
}

void DbSlider::showCustomValueEditor()
{
    const auto heading = getTitle().isNotEmpty() ? getTitle() : juce::String ("Set value");
    const auto curText = getTextFromValue (getValue()).trim();
    const auto hint = customRangeHint.isNotEmpty()
                    ? customRangeHint
                    : (getTextFromValue (getMinimum()).trim() + " .. " + getTextFromValue (getMaximum()).trim());
    const double defVal = isDoubleClickReturnEnabled() ? getDoubleClickReturnValue() : homeValue;

    juce::Component::SafePointer<DbSlider> safe (this);
    showCustomValuePopup (
        this, getScreenBounds(), heading, curText, hint,
        [safe] (const juce::String& text)
        {
            if (safe == nullptr)
                return;
            if (safe->onCustomText)
            {
                safe->onCustomText (text);
                return;
            }
            const auto t = text.trim();
            double val = 0.0;
            if ((t.startsWithIgnoreCase ("-inf") || t.equalsIgnoreCase ("inf")) && safe->getMinimum() <= -60.0)
            {
                val = safe->getMinimum();
            }
            else if (safe->valueFromTextFunction != nullptr)
            {
                val = safe->valueFromTextFunction (t);
            }
            else
            {
                const auto clean = t.trimCharactersAtStart ("+ ");
                val = clean.getDoubleValue();
                if (safe->getMaximum() >= 1000.0 && clean.containsIgnoreCase ("k"))
                    val *= 1000.0;
            }
            safe->setValue (juce::jlimit (safe->getMinimum(), safe->getMaximum(), val), juce::sendNotificationSync);
        },
        [safe, defVal]
        {
            if (safe != nullptr)
                safe->setValue (juce::jlimit (safe->getMinimum(), safe->getMaximum(), defVal), juce::sendNotificationSync);
        });
}

//==============================================================================
// PanKnob

PanKnob::PanKnob()
{
    setWantsKeyboardFocus (true);
    makeClickable (*this);
}

void PanKnob::setState (int newMode, int newLaw, double balancePct, double leftPct, double rightPct)
{
    const int m = juce::jlimit (0, 1, newMode);
    const int l = juce::jlimit (0, 2, newLaw);
    const double b  = juce::jlimit (-100.0, 100.0, balancePct);
    const double pl = juce::jlimit (-100.0, 100.0, leftPct);
    const double pr = juce::jlimit (-100.0, 100.0, rightPct);
    if (m == mode && l == law
        && std::abs (b - balance) < 0.01 && std::abs (pl - left) < 0.01 && std::abs (pr - right) < 0.01)
        return;
    mode = m;
    law = l;
    balance = b;
    left = pl;
    right = pr;
    repaint();
}

juce::Point<float> PanKnob::knobCentre() const noexcept
{
    return getLocalBounds().toFloat().reduced (1.5f).getCentre();
}

float PanKnob::ringRadius() const noexcept
{
    const auto bounds = getLocalBounds().toFloat().reduced (1.5f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const float ringW = radius >= 12.0f ? 2.6f : 2.2f;
    return radius - ringW * 0.5f;
}

float PanKnob::capRadius() const noexcept
{
    const auto bounds = getLocalBounds().toFloat().reduced (1.5f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const float ringW = radius >= 12.0f ? 2.6f : 2.2f;
    return juce::jmax (3.0f, radius - ringW - 1.8f);
}

float PanKnob::valueToAngle (double pct) noexcept
{
    const float prop = (float) juce::jlimit (0.0, 1.0, (pct + 100.0) / 200.0);
    return startAngle + prop * (endAngle - startAngle);
}

juce::Point<float> PanKnob::dotPos (double pct) const noexcept
{
    return knobCentre().getPointOnCircumference (ringRadius(), valueToAngle (pct));
}

PanKnob::Target PanKnob::hitTarget (juce::Point<float> p) const noexcept
{
    if (mode == 1)
    {
        const float dL = p.getDistanceFrom (dotPos (left));
        const float dR = p.getDistanceFrom (dotPos (right));
        const float hitR = 8.5f;
        if (dL <= hitR || dR <= hitR)
        {
            if (dL <= dR)
                return LeftDot;
            return RightDot;
        }
    }
    return Center;
}

juce::String PanKnob::formatPan (double pct)
{
    const int n = juce::roundToInt (std::abs (pct));
    if (n == 0)
        return "Center";
    return (pct < 0.0 ? "L " : "R ") + juce::String (n) + "%";
}

void PanKnob::showBubble() const
{
    if (! DeskEvents::valueBubble)
        return;
    juce::String txt;
    if (dragTarget == LeftDot)       txt = "L ch: " + formatPan (left);
    else if (dragTarget == RightDot) txt = "R ch: " + formatPan (right);
    else if (mode == 1)
    {
        auto shortFmt = [] (double v)
        {
            const int n = juce::roundToInt (std::abs (v));
            return n == 0 ? juce::String ("C") : (v < 0.0 ? "L" : "R") + juce::String (n);
        };
        txt = shortFmt (left) + " · " + shortFmt (right);
    }
    else
        txt = formatPan (balance);
    DeskEvents::valueBubble (*const_cast<PanKnob*> (this), txt);
}

void PanKnob::notify()
{
    if (onChange)
        onChange (mode, law, balance, left, right);
}

void PanKnob::resetAll()
{
    balance = 0.0;
    left = -100.0;
    right = 100.0;
    notify();
    repaint();
}

void PanKnob::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto bounds = getLocalBounds().toFloat().reduced (1.5f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = knobCentre();
    const float ringW = radius >= 12.0f ? 2.6f : 2.2f;
    const float ringR = ringRadius();
    const float capR = capRadius();
    const float alpha = isEnabled() ? 1.0f : 0.45f;

    // Recessed full-travel ring.
    juce::Path track;
    track.addCentredArc (centre.x, centre.y, ringR, ringR, 0.0f, startAngle, endAngle, true);
    g.setColour (t.meterWell.withMultipliedAlpha (alpha));
    g.strokePath (track, juce::PathStrokeType (ringW, juce::PathStrokeType::curved, juce::PathStrokeType::butt));

    if (mode == 1)
    {
        const float aL = valueToAngle (left);
        const float aR = valueToAngle (right);
        const bool isDefault = std::abs (left + 100.0) < 0.5 && std::abs (right - 100.0) < 0.5;
        if (std::abs (aR - aL) > 0.02f)
        {
            juce::Path spread;
            spread.addCentredArc (centre.x, centre.y, ringR, ringR, 0.0f,
                                  juce::jmin (aL, aR), juce::jmax (aL, aR), true);
            g.setColour ((isDefault ? t.textDim.withAlpha (0.30f) : t.meterLow.withAlpha (0.85f)).withMultipliedAlpha (alpha));
            g.strokePath (spread, juce::PathStrokeType (ringW, juce::PathStrokeType::curved, juce::PathStrokeType::butt));
        }
    }
    else
    {
        const float a = valueToAngle (balance);
        if (std::abs (a) > 0.01f)
        {
            juce::Path val;
            val.addCentredArc (centre.x, centre.y, ringR, ringR, 0.0f, juce::jmin (0.0f, a), juce::jmax (0.0f, a), true);
            g.setColour (t.text.withMultipliedAlpha (alpha));
            g.strokePath (val, juce::PathStrokeType (ringW, juce::PathStrokeType::curved, juce::PathStrokeType::butt));
        }
    }

    // Raised cap + center pointer line (straight up when centered).
    const auto cap = juce::Rectangle<float> (capR * 2.0f, capR * 2.0f).withCentre (centre);
    g.setGradientFill (juce::ColourGradient::vertical (t.raised.brighter (t.dark ? 0.12f : 0.4f).withMultipliedAlpha (alpha), cap.getY(),
                                                       t.raised.darker (t.dark ? 0.12f : 0.06f).withMultipliedAlpha (alpha), cap.getBottom()));
    g.fillEllipse (cap);
    g.setColour (t.controlEdge.withMultipliedAlpha (0.6f * alpha));
    g.drawEllipse (cap.reduced (0.5f), 1.0f);

    const float pointerAngle = valueToAngle (mode == 1 ? (left + right) * 0.5 : balance);
    g.setColour (t.text.withMultipliedAlpha (alpha));
    g.drawLine ({ centre.getPointOnCircumference (capR * 0.22f, pointerAngle),
                  centre.getPointOnCircumference (capR * 0.94f, pointerAngle) }, 1.8f);

    // Green center detent dot at 12 o'clock (matches GP Mix-Lite pan pot).
    const auto topDot = centre.getPointOnCircumference (ringR, 0.0f);
    g.setColour (t.meterLow.withMultipliedAlpha (alpha));
    g.fillEllipse (topDot.x - 1.5f, topDot.y - 1.5f, 3.0f, 3.0f);

    // Draggable white L and R endpoint dots in Stereo Pan (Dual) mode.
    if (mode == 1)
    {
        auto drawDot = [&] (double pct, Target which)
        {
            const auto pt = dotPos (pct);
            const bool active = (dragTarget == which || hoverTarget == which);
            const float r = active ? 3.3f : 2.4f;
            g.setColour ((active ? t.accent : juce::Colours::white).withMultipliedAlpha (alpha));
            g.fillEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
            g.setColour (juce::Colours::black.withAlpha ((t.dark ? 0.50f : 0.65f) * alpha));
            g.drawEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f, 0.9f);
        };
        if (hoverTarget == LeftDot || dragTarget == LeftDot)
        {
            drawDot (right, RightDot);
            drawDot (left, LeftDot);
        }
        else
        {
            drawDot (left, LeftDot);
            drawDot (right, RightDot);
        }
    }

    if (hasKeyboardFocus (false))
    {
        g.setColour (t.focus);
        g.drawEllipse (bounds.expanded (1.0f), 1.5f);
    }
}

void PanKnob::mouseMove (const juce::MouseEvent& e)
{
    if (! isEnabled()) return;
    const auto next = hitTarget (e.position);
    if (next != hoverTarget)
    {
        hoverTarget = next;
        setMouseCursor ((next == LeftDot || next == RightDot)
                            ? juce::MouseCursor::PointingHandCursor
                            : juce::MouseCursor::UpDownLeftRightResizeCursor);
        repaint();
    }
}

void PanKnob::mouseExit (const juce::MouseEvent&)
{
    if (hoverTarget != None)
    {
        hoverTarget = None;
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        repaint();
    }
}

void PanKnob::mouseDown (const juce::MouseEvent& e)
{
    if (! isEnabled()) return;
    if (e.mods.isPopupMenu())
    {
        showMenu();
        return;
    }
    grabKeyboardFocus();
    dragTarget = hitTarget (e.position);
    dragStartPos = e.position;
    dragStartBal = balance;
    dragStartL = left;
    dragStartR = right;
    showBubble();
    repaint();
}

void PanKnob::mouseDrag (const juce::MouseEvent& e)
{
    if (! isEnabled() || dragTarget == None) return;
    const bool fine = e.mods.isShiftDown();
    const double mult = fine ? 0.25 : 1.0;
    const double delta = ((e.position.x - dragStartPos.x) + (dragStartPos.y - e.position.y)) * (200.0 / 150.0) * mult;

    auto angleToPct = [this] (juce::Point<float> p)
    {
        const auto c = knobCentre();
        const float raw = std::atan2 (p.x - c.x, c.y - p.y);
        const float clamped = juce::jlimit (startAngle, endAngle,
                                            std::abs (raw) > endAngle ? (raw < 0.0f ? startAngle : endAngle) : raw);
        const float prop = (clamped - startAngle) / (endAngle - startAngle);
        return std::round (juce::jlimit (-100.0, 100.0, (double) prop * 200.0 - 100.0));
    };

    if (dragTarget == LeftDot)
        left = fine ? std::round (juce::jlimit (-100.0, 100.0, dragStartL + delta)) : angleToPct (e.position);
    else if (dragTarget == RightDot)
        right = fine ? std::round (juce::jlimit (-100.0, 100.0, dragStartR + delta)) : angleToPct (e.position);
    else if (mode == 1)
    {
        left  = std::round (juce::jlimit (-100.0, 100.0, dragStartL + delta));
        right = std::round (juce::jlimit (-100.0, 100.0, dragStartR + delta));
    }
    else
        balance = std::round (juce::jlimit (-100.0, 100.0, dragStartBal + delta));

    notify();
    showBubble();
    repaint();
}

void PanKnob::mouseUp (const juce::MouseEvent&)
{
    if (dragTarget != None)
    {
        dragTarget = None;
        if (DeskEvents::valueBubble) DeskEvents::valueBubble (*this, {});
        repaint();
    }
}

void PanKnob::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! isEnabled() || e.mods.isPopupMenu()) return;
    const auto hit = hitTarget (e.position);
    if (mode == 1 && hit == LeftDot)
        left = -100.0;
    else if (mode == 1 && hit == RightDot)
        right = 100.0;
    else
    {
        balance = 0.0;
        left = -100.0;
        right = 100.0;
    }
    notify();
    repaint();
}

void PanKnob::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (! isEnabled() || wheel.deltaY == 0.0f) return;
    const double step = (wheel.deltaY > 0.0f ? 1.0 : -1.0) * (e.mods.isShiftDown() ? 1.0 : 5.0);
    if (mode == 1)
    {
        left  = std::round (juce::jlimit (-100.0, 100.0, left + step));
        right = std::round (juce::jlimit (-100.0, 100.0, right + step));
    }
    else
        balance = std::round (juce::jlimit (-100.0, 100.0, balance + step));
    notify();
    repaint();
}

bool PanKnob::keyPressed (const juce::KeyPress& k)
{
    if (! isEnabled()) return false;
    const double step = k.getModifiers().isShiftDown() ? 1.0 : 5.0;
    double delta = 0.0;
    if (k.isKeyCode (juce::KeyPress::upKey) || k.isKeyCode (juce::KeyPress::rightKey))       delta = step;
    else if (k.isKeyCode (juce::KeyPress::downKey) || k.isKeyCode (juce::KeyPress::leftKey)) delta = -step;
    else if (k.isKeyCode (juce::KeyPress::pageUpKey))                                        delta = 20.0;
    else if (k.isKeyCode (juce::KeyPress::pageDownKey))                                      delta = -20.0;
    else if (k.isKeyCode (juce::KeyPress::homeKey)) { resetAll(); return true; }
    else return false;

    if (mode == 1)
    {
        left  = std::round (juce::jlimit (-100.0, 100.0, left + delta));
        right = std::round (juce::jlimit (-100.0, 100.0, right + delta));
    }
    else
        balance = std::round (juce::jlimit (-100.0, 100.0, balance + delta));
    notify();
    repaint();
    return true;
}

void PanKnob::showValueEditor()
{
    auto parseOne = [] (juce::String s, double& out) -> bool
    {
        s = s.trim().toLowerCase();
        if (s.isEmpty()) return false;
        if (s == "c" || s == "center" || s == "centre") { out = 0.0; return true; }
        int dir = 0;
        if (s.startsWith ("left"))       { dir = -1; s = s.substring (4).trimStart(); }
        else if (s.startsWith ("right")) { dir =  1; s = s.substring (5).trimStart(); }
        else if (s.startsWithChar ('l')) { dir = -1; s = s.substring (1).trimStart(); }
        else if (s.startsWithChar ('r')) { dir =  1; s = s.substring (1).trimStart(); }
        if (s.endsWithChar ('%')) s = s.dropLastCharacters (1).trimEnd();
        s = s.trimCharactersAtStart ("+ ");
        if (s.isEmpty() || ! s.containsOnly ("-0123456789.") || s == "-") return false;
        const double v = s.getDoubleValue();
        if (! std::isfinite (v)) return false;
        out = juce::jlimit (-100.0, 100.0, dir != 0 ? (double) dir * std::abs (v) : v);
        return true;
    };

    const juce::String curText = mode == 1
        ? (formatPan (left) + ", " + formatPan (right))
        : formatPan (balance);
    const juce::String hint = mode == 1
        ? "L -100 .. R +100%  (or 'L50, R20')"
        : "L -100 .. R +100%";

    juce::Component::SafePointer<PanKnob> safe (this);
    showCustomValuePopup (
        this, getScreenBounds(), getTitle().isNotEmpty() ? getTitle() : juce::String ("Pan"), curText, hint,
        [safe, parseOne] (const juce::String& text)
        {
            if (safe == nullptr) return;
            auto t = text.trim();
            if (safe->mode == 1 && (t.containsChar (',') || t.containsChar ('/')))
            {
                const char* sep = t.containsChar (',') ? "," : "/";
                double pl = safe->left, pr = safe->right;
                if (parseOne (t.upToFirstOccurrenceOf (sep, false, false), pl)
                    && parseOne (t.fromFirstOccurrenceOf (sep, false, false), pr))
                {
                    safe->left = std::round (pl);
                    safe->right = std::round (pr);
                    safe->notify();
                    safe->repaint();
                }
                return;
            }
            double v = 0.0;
            if (! parseOne (t, v)) return;
            if (safe->mode == 1)
            {
                const double shift = v - (safe->left + safe->right) * 0.5;
                safe->left  = std::round (juce::jlimit (-100.0, 100.0, safe->left + shift));
                safe->right = std::round (juce::jlimit (-100.0, 100.0, safe->right + shift));
            }
            else
                safe->balance = std::round (v);
            safe->notify();
            safe->repaint();
        },
        [safe] { if (safe != nullptr) safe->resetAll(); });
}

void PanKnob::showSliders()
{
    struct Popover final : public juce::Component
    {
        juce::Component::SafePointer<PanKnob> owner;
        juce::TextButton dualBtn { "Dual (L / R)" }, balBtn { "Balance" };
        juce::Label lblL { {}, "Left (L)" }, lblR { {}, "Right (R)" }, lblBal { {}, "Pan" };
        juce::Slider slL, slR, slBal;
        juce::Label valL, valR, valBal;
        juce::TextButton lawBtns[3];
        juce::TextButton swapBtn { "Swap L/R" }, monoBtn { "Mono" }, resetBtn { "Reset" };

        explicit Popover (PanKnob& k) : owner (&k)
        {
            const char* lawNames[3] { "-3 dB", "-4.5 dB", "-6 dB" };

            auto setupBtn = [this] (juce::TextButton& b)
            {
                b.setClickingTogglesState (false);
                addAndMakeVisible (b);
            };
            setupBtn (dualBtn);
            setupBtn (balBtn);
            dualBtn.onClick = [this] { if (owner != nullptr) { owner->mode = 1; owner->notify(); owner->repaint(); sync(); } };
            balBtn.onClick  = [this] { if (owner != nullptr) { owner->mode = 0; owner->notify(); owner->repaint(); sync(); } };

            auto setupSlider = [this] (juce::Label& lbl, juce::Slider& sl, juce::Label& val, double def)
            {
                lbl.setFont (Theme::ui (11.0f, true));
                lbl.setColour (juce::Label::textColourId, Theme::p().textDim);
                addAndMakeVisible (lbl);

                sl.setSliderStyle (juce::Slider::LinearHorizontal);
                sl.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
                sl.setRange (-100.0, 100.0, 1.0);
                sl.setDoubleClickReturnValue (true, def);
                addAndMakeVisible (sl);

                val.setFont (Theme::mono (10.5f));
                val.setJustificationType (juce::Justification::centredRight);
                addAndMakeVisible (val);
            };
            setupSlider (lblL, slL, valL, -100.0);
            setupSlider (lblR, slR, valR,  100.0);
            setupSlider (lblBal, slBal, valBal, 0.0);

            slL.onValueChange = [this]
            {
                if (owner == nullptr) return;
                owner->left = slL.getValue();
                valL.setText (PanKnob::formatPan (owner->left), juce::dontSendNotification);
                owner->notify(); owner->repaint();
            };
            slR.onValueChange = [this]
            {
                if (owner == nullptr) return;
                owner->right = slR.getValue();
                valR.setText (PanKnob::formatPan (owner->right), juce::dontSendNotification);
                owner->notify(); owner->repaint();
            };
            slBal.onValueChange = [this]
            {
                if (owner == nullptr) return;
                owner->balance = slBal.getValue();
                valBal.setText (PanKnob::formatPan (owner->balance), juce::dontSendNotification);
                owner->notify(); owner->repaint();
            };

            for (int i = 0; i < 3; ++i)
            {
                lawBtns[i].setButtonText (lawNames[i]);
                addAndMakeVisible (lawBtns[i]);
                lawBtns[i].onClick = [this, i]
                {
                    if (owner == nullptr) return;
                    owner->law = i; owner->notify(); owner->repaint(); sync();
                };
            }

            setupBtn (swapBtn);
            setupBtn (monoBtn);
            setupBtn (resetBtn);
            swapBtn.onClick = [this]
            {
                if (owner == nullptr) return;
                std::swap (owner->left, owner->right);
                owner->notify(); owner->repaint(); sync();
            };
            monoBtn.onClick = [this]
            {
                if (owner == nullptr) return;
                owner->left = 0.0; owner->right = 0.0;
                owner->notify(); owner->repaint(); sync();
            };
            resetBtn.onClick = [this]
            {
                if (owner == nullptr) return;
                owner->resetAll(); sync();
            };

            setSize (272, 186);
            sync();
        }

        void sync()
        {
            if (owner == nullptr) return;
            const bool dual = owner->mode == 1;
            const auto& t = Theme::p();
            auto styleToggle = [&t] (juce::TextButton& b, bool on)
            {
                b.setColour (juce::TextButton::buttonColourId, on ? t.accent : t.raised);
                b.setColour (juce::TextButton::textColourOffId, on ? t.onAccent : t.text);
            };
            styleToggle (dualBtn, dual);
            styleToggle (balBtn, ! dual);
            for (int i = 0; i < 3; ++i)
                styleToggle (lawBtns[i], owner->law == i);

            lblL.setVisible (dual); slL.setVisible (dual); valL.setVisible (dual);
            lblR.setVisible (dual); slR.setVisible (dual); valR.setVisible (dual);
            lblBal.setVisible (! dual); slBal.setVisible (! dual); valBal.setVisible (! dual);
            swapBtn.setEnabled (dual);
            monoBtn.setEnabled (dual);

            slL.setValue (owner->left, juce::dontSendNotification);
            slR.setValue (owner->right, juce::dontSendNotification);
            slBal.setValue (owner->balance, juce::dontSendNotification);
            valL.setText (PanKnob::formatPan (owner->left), juce::dontSendNotification);
            valR.setText (PanKnob::formatPan (owner->right), juce::dontSendNotification);
            valBal.setText (PanKnob::formatPan (owner->balance), juce::dontSendNotification);
            resized();
            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (Theme::p().panel);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12, 10);
            auto modeRow = r.removeFromTop (24);
            dualBtn.setBounds (modeRow.removeFromLeft ((modeRow.getWidth() - 6) / 2));
            modeRow.removeFromLeft (6);
            balBtn.setBounds (modeRow);
            r.removeFromTop (12);

            auto layoutRow = [] (juce::Rectangle<int> row, juce::Label& l, juce::Slider& s, juce::Label& v)
            {
                l.setBounds (row.removeFromLeft (52));
                v.setBounds (row.removeFromRight (48));
                s.setBounds (row);
            };

            const bool dual = owner == nullptr || owner->mode == 1;
            if (dual)
            {
                layoutRow (r.removeFromTop (24), lblL, slL, valL);
                r.removeFromTop (6);
                layoutRow (r.removeFromTop (24), lblR, slR, valR);
            }
            else
            {
                r.removeFromTop (15);
                layoutRow (r.removeFromTop (24), lblBal, slBal, valBal);
                r.removeFromTop (15);
            }
            r.removeFromTop (12);

            auto lawRow = r.removeFromTop (24);
            const int lw = (lawRow.getWidth() - 8) / 3;
            for (int i = 0; i < 3; ++i)
            {
                lawBtns[i].setBounds (lawRow.removeFromLeft (lw));
                if (i < 2) lawRow.removeFromLeft (4);
            }
            r.removeFromTop (8);

            auto actRow = r.removeFromTop (24);
            const int aw = (actRow.getWidth() - 8) / 3;
            swapBtn.setBounds (actRow.removeFromLeft (aw));
            actRow.removeFromLeft (4);
            monoBtn.setBounds (actRow.removeFromLeft (aw));
            actRow.removeFromLeft (4);
            resetBtn.setBounds (actRow);
        }
    };

    auto pop = std::make_unique<Popover> (*this);
    auto* top = getTopLevelComponent();
    if (top == nullptr) return;
    juce::CallOutBox::launchAsynchronously (std::move (pop), top->getLocalArea (this, getLocalBounds()), top);
}

void PanKnob::showMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader (mode == 1
        ? ("Stereo Pan (L: " + formatPan (left) + ", R: " + formatPan (right) + ")")
        : ("Balance (" + formatPan (balance) + ")"));
    menu.addItem ("L / R sliders...", [this] { showSliders(); });
    menu.addSeparator();
    menu.addItem ("Balance (single knob)", true, mode == 0, [this]
    {
        mode = 0;
        notify();
        repaint();
    });
    menu.addItem ("Stereo Pan (dual L / R)", true, mode == 1, [this]
    {
        mode = 1;
        notify();
        repaint();
    });
    menu.addSeparator();
    menu.addSectionHeader ("Pan law");
    menu.addItem ("-3 dB (constant power)", true, law == 0, [this] { law = 0; notify(); repaint(); });
    menu.addItem ("-4.5 dB",                true, law == 1, [this] { law = 1; notify(); repaint(); });
    menu.addItem ("-6 dB (linear)",         true, law == 2, [this] { law = 2; notify(); repaint(); });
    menu.addSeparator();
    menu.addItem ("Set value...", [this] { showValueEditor(); });
    if (mode == 1)
    {
        menu.addItem ("Swap L / R", [this] { std::swap (left, right); notify(); repaint(); });
        menu.addItem ("Collapse to mono (C)", [this] { left = 0.0; right = 0.0; notify(); repaint(); });
    }
    menu.addItem ("Reset pan", [this] { resetAll(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withDeletionCheck (*this).withMousePosition());
}

//==============================================================================
// FaderSection

FaderSection::FaderSection (std::atomic<float>& peakL, std::atomic<float>& peakR,
                            std::atomic<float>& rmsL, std::atomic<float>& rmsR, const juce::String& ownerName)
    : meter (peakL, peakR, rmsL, rmsR)
{
    fader.setRange (-60.0, 12.0, 0.1);
    fader.setSkewFactorFromMidPoint (-12.0);
    fader.setDoubleClickReturnValue (true, 0.0);
    fader.snapHome = true;
    fader.setTextBoxStyle (juce::Slider::TextBoxAbove, false, 64, 20);
    fader.textFromValueFunction = [] (double v) { return v <= -60.0 ? juce::String ("-inf") : (v > 0 ? "+" : "") + juce::String (v, 1); };
    fader.valueFromTextFunction = [] (const juce::String& s) { return s.trim().startsWithIgnoreCase ("-inf") ? -60.0 : s.getDoubleValue(); };
    fader.setTitle (ownerName + " fader");
    fader.setTooltip ("Level in dB. Drag, scroll or use the arrow keys (Shift for fine steps, Page Up/Down for 6 dB). "
                      "Double-click or press Home for 0 dB. Click the number to type a value.");
    fader.setWantsKeyboardFocus (true);
    makeClickable (fader);
    addAndMakeVisible (fader);

    meter.setTitle (ownerName + " meter");
    addAndMakeVisible (meter);
}

void FaderSection::tick()
{
    meter.tick();

    // Held peak above the meter, the number you check for headroom.
    const float db = meter.getPeakHoldDb();
    const auto text = db <= -60.0f ? juce::String ("-inf")
                    : db > -10.0f  ? juce::String (db, 1)
                                   : juce::String (juce::roundToInt (db));
    if (text != peakText)
    {
        peakText = text;
        repaint (peakArea);
    }
}

void FaderSection::resized()
{
    auto r = getLocalBounds();
    const int availW = r.getWidth();
    const int scaleW = availW >= 104 ? 24 : availW >= 78 ? 18 : 0;
    const int meterW = availW >= 100 ? 26 : 20;
    const int gap = availW >= 100 ? 5 : 4;
    auto content = r.withSizeKeepingCentre (juce::jmin (availW, preferredWidth), r.getHeight());

    content.removeFromLeft (scaleW);
    auto meterArea = content.removeFromRight (meterW);
    content.removeFromRight (gap);
    const int boxH = r.getHeight() < 150 ? 18 : 20;
    fader.setTextBoxStyle (juce::Slider::TextBoxAbove, false, juce::jlimit (36, 64, content.getWidth()), boxH);
    fader.setBounds (content);

    peakArea = meterArea.removeFromTop (fader.getTextBoxHeight()).expanded (3, 0);
    meterArea.removeFromTop (4);
    meter.setBounds (meterArea);
}

void FaderSection::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();

    // Recessed value box behind the fader dB readout (mockup .fader-box style).
    const float boxW = (float) juce::jlimit (36, 64, fader.getWidth());
    const auto boxRect = juce::Rectangle<float> ((float) fader.getBounds().getCentreX() - boxW * 0.5f, (float) fader.getY(),
                                                 boxW, (float) fader.getTextBoxHeight());
    g.setColour (t.selBg);
    g.fillRoundedRectangle (boxRect, Theme::controlRadius);
    g.setColour (t.line);
    g.drawRoundedRectangle (boxRect.reduced (0.5f), Theme::controlRadius, 1.0f);

    // Held peak. At or above 0 dBFS the number turns full-strength with a red bar under it
    // (the red is a second cue; the text itself keeps 4.5:1).
    const bool over = meter.getPeakHoldDb() >= 0.0f;
    g.setFont (Theme::mono (10.5f));
    g.setColour (over ? t.text : t.textDim);
    g.drawText (peakText, peakArea, juce::Justification::centred);
    if (over)
    {
        g.setColour (t.meterHigh);
        g.fillRect (peakArea.getX() + 4, peakArea.getBottom() - 2, peakArea.getWidth() - 8, 2);
    }

    const int scaleRight = fader.getX() - 2;
    if (scaleRight < 16)
        return;

    const int zeroY = fader.getY() + (int) fader.getPositionOfValue (0.0);
    int lastLabelY = -100;

    g.setFont (Theme::mono (10.0f));
    for (double db : { 0.0, 6.0, -6.0, -15.0, -30.0, -60.0 })
    {
        const int y = fader.getY() + (int) fader.getPositionOfValue (db);
        g.setColour (db == 0.0 ? t.textDim : t.textFaint);
        g.fillRect (scaleRight - (db == 0.0 ? 6 : 4), y, db == 0.0 ? 6 : 4, 1);

        if (db != 0.0 && (std::abs (y - lastLabelY) < 11 || std::abs (y - zeroY) < 11))
            continue;
        if (db != 0.0)
            lastLabelY = y;

        const auto label = db <= -60.0 ? juce::String::fromUTF8 ("-\xe2\x88\x9e") : (db > 0 ? "+" : "") + juce::String ((int) db);
        g.drawText (label, 0, y - 6, scaleRight - 8, 12, juce::Justification::centredRight);
    }
}

//==============================================================================
// TapeLabel

const char* StripIcons::name (int icon)
{
    static const char* const names[count] {
        "None", "Mic", "Headphones", "Music", "Game", "Chat",
        "Browser", "Media", "Pads", "Guest",
        "Speaker", "Stream", "Record", "Guitar", "Keys", "Drums",
        "Phone", "Desktop", "Cable", "Camera", "Podcast", "Alert",
        "Radio", "Star",
        "Bolt", "Heart", "Flame", "Robot", "Laptop", "Film",
        "Sliders", "Moon", "Sun", "Trophy", "Smile", "Flag"
    };
    return juce::isPositiveAndBelow (icon, count) ? names[icon] : names[0];
}

void StripIcons::draw (juce::Graphics& g, int icon, juce::Rectangle<float> area, juce::Colour colour)
{
    if (icon <= 0 || icon >= count)
        return;
    const auto a = area.withSizeKeepingCentre (juce::jmin (area.getWidth(), area.getHeight()), juce::jmin (area.getWidth(), area.getHeight()));
    const float s = a.getWidth(), x = a.getX(), y = a.getY(), cx = a.getCentreX(), cy = a.getCentreY();
    const float halfPi = juce::MathConstants<float>::halfPi;
    const juce::PathStrokeType stroke (juce::jmax (1.2f, s * 0.1f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    g.setColour (colour);
    juce::Path p;

    switch (icon)
    {
        case 1:   // mic
            g.fillRoundedRectangle (x + 0.34f * s, y + 0.06f * s, 0.32f * s, 0.5f * s, 0.16f * s);
            p.addCentredArc (cx, y + 0.42f * s, 0.27f * s, 0.27f * s, 0.0f, halfPi, halfPi * 3.0f, true);
            p.startNewSubPath (cx, y + 0.7f * s);  p.lineTo (cx, y + 0.9f * s);
            p.startNewSubPath (x + 0.32f * s, y + 0.92f * s);  p.lineTo (x + 0.68f * s, y + 0.92f * s);
            g.strokePath (p, stroke);
            break;
        case 2:   // headphones
            p.addCentredArc (cx, y + 0.55f * s, 0.38f * s, 0.38f * s, 0.0f, -halfPi, halfPi, true);
            g.strokePath (p, stroke);
            g.fillRoundedRectangle (x + 0.06f * s, y + 0.52f * s, 0.2f * s, 0.38f * s, 0.06f * s);
            g.fillRoundedRectangle (x + 0.74f * s, y + 0.52f * s, 0.2f * s, 0.38f * s, 0.06f * s);
            break;
        case 3:   // music note
            g.fillEllipse (x + 0.16f * s, y + 0.64f * s, 0.34f * s, 0.26f * s);
            p.startNewSubPath (x + 0.47f * s, y + 0.76f * s);  p.lineTo (x + 0.47f * s, y + 0.1f * s);
            p.lineTo (x + 0.8f * s, y + 0.3f * s);
            g.strokePath (p, stroke);
            break;
        case 4:   // game controller
            p.addRoundedRectangle (x + 0.05f * s, y + 0.28f * s, 0.9f * s, 0.48f * s, 0.22f * s);
            p.startNewSubPath (x + 0.22f * s, y + 0.52f * s);  p.lineTo (x + 0.42f * s, y + 0.52f * s);
            p.startNewSubPath (x + 0.32f * s, y + 0.42f * s);  p.lineTo (x + 0.32f * s, y + 0.62f * s);
            g.strokePath (p, stroke);
            g.fillEllipse (x + 0.6f * s, y + 0.4f * s, 0.12f * s, 0.12f * s);
            g.fillEllipse (x + 0.72f * s, y + 0.52f * s, 0.12f * s, 0.12f * s);
            break;
        case 5:   // chat bubble
            p.addRoundedRectangle (x + 0.08f * s, y + 0.12f * s, 0.84f * s, 0.56f * s, 0.16f * s);
            p.startNewSubPath (x + 0.3f * s, y + 0.68f * s);  p.lineTo (x + 0.24f * s, y + 0.9f * s);
            p.lineTo (x + 0.48f * s, y + 0.68f * s);
            g.strokePath (p, stroke);
            break;
        case 6:   // browser (globe)
            p.addEllipse (x + 0.08f * s, y + 0.08f * s, 0.84f * s, 0.84f * s);
            p.addEllipse (x + 0.3f * s, y + 0.08f * s, 0.4f * s, 0.84f * s);
            p.startNewSubPath (x + 0.08f * s, y + 0.5f * s);  p.lineTo (x + 0.92f * s, y + 0.5f * s);
            g.strokePath (p, stroke);
            break;
        case 7:   // media (play)
            p.addTriangle (x + 0.24f * s, y + 0.12f * s, x + 0.24f * s, y + 0.88f * s, x + 0.86f * s, y + 0.5f * s);
            g.fillPath (p);
            break;
        case 8:   // pads
            for (int i = 0; i < 4; ++i)
                g.fillRoundedRectangle (x + (0.1f + 0.44f * (float) (i % 2)) * s, y + (0.1f + 0.44f * (float) (i / 2)) * s,
                                        0.36f * s, 0.36f * s, 0.06f * s);
            break;
        case 9:   // guest (person)
            g.fillEllipse (x + 0.32f * s, y + 0.06f * s, 0.36f * s, 0.36f * s);
            p.addCentredArc (cx, y + 0.95f * s, 0.4f * s, 0.42f * s, 0.0f, -halfPi, halfPi, true);
            g.strokePath (p, stroke);
            break;
        case 10:  // speaker (cone + sound arcs)
            p.startNewSubPath (x + 0.08f * s, y + 0.36f * s);
            p.lineTo (x + 0.26f * s, y + 0.36f * s);
            p.lineTo (x + 0.50f * s, y + 0.14f * s);
            p.lineTo (x + 0.50f * s, y + 0.86f * s);
            p.lineTo (x + 0.26f * s, y + 0.64f * s);
            p.lineTo (x + 0.08f * s, y + 0.64f * s);
            p.closeSubPath();
            g.fillPath (p);
            p.clear();
            p.addCentredArc (x + 0.52f * s, cy, 0.20f * s, 0.20f * s, 0.0f, 0.45f, 2.69f, true);
            p.addCentredArc (x + 0.52f * s, cy, 0.36f * s, 0.36f * s, 0.0f, 0.45f, 2.69f, true);
            g.strokePath (p, stroke);
            break;
        case 11:  // stream (broadcast dot + signal waves)
            g.fillEllipse (cx - 0.11f * s, cy - 0.11f * s, 0.22f * s, 0.22f * s);
            p.addCentredArc (cx, cy, 0.27f * s, 0.27f * s, 0.0f, 0.6f, 2.54f, true);
            p.addCentredArc (cx, cy, 0.27f * s, 0.27f * s, 0.0f, -2.54f, -0.6f, true);
            p.addCentredArc (cx, cy, 0.44f * s, 0.44f * s, 0.0f, 0.65f, 2.49f, true);
            p.addCentredArc (cx, cy, 0.44f * s, 0.44f * s, 0.0f, -2.49f, -0.65f, true);
            g.strokePath (p, stroke);
            break;
        case 12:  // record (ring + centre disc)
            p.addEllipse (x + 0.09f * s, y + 0.09f * s, 0.82f * s, 0.82f * s);
            g.strokePath (p, stroke);
            g.fillEllipse (x + 0.28f * s, y + 0.28f * s, 0.44f * s, 0.44f * s);
            break;
        case 13:  // guitar (body + neck)
            p.addEllipse (x + 0.08f * s, y + 0.40f * s, 0.52f * s, 0.52f * s);
            p.startNewSubPath (x + 0.48f * s, y + 0.52f * s);
            p.lineTo (x + 0.88f * s, y + 0.12f * s);
            p.startNewSubPath (x + 0.78f * s, y + 0.08f * s);
            p.lineTo (x + 0.92f * s, y + 0.22f * s);
            g.strokePath (p, stroke);
            g.fillEllipse (x + 0.27f * s, y + 0.59f * s, 0.14f * s, 0.14f * s);
            break;
        case 14:  // keys (piano keyboard)
            p.addRoundedRectangle (x + 0.07f * s, y + 0.16f * s, 0.86f * s, 0.68f * s, 0.08f * s);
            p.startNewSubPath (x + 0.36f * s, y + 0.16f * s);  p.lineTo (x + 0.36f * s, y + 0.84f * s);
            p.startNewSubPath (x + 0.64f * s, y + 0.16f * s);  p.lineTo (x + 0.64f * s, y + 0.84f * s);
            g.strokePath (p, stroke);
            g.fillRect (x + 0.27f * s, y + 0.16f * s, 0.17f * s, 0.40f * s);
            g.fillRect (x + 0.56f * s, y + 0.16f * s, 0.17f * s, 0.40f * s);
            break;
        case 15:  // drums (snare shell + crossed sticks)
            p.addRoundedRectangle (x + 0.10f * s, y + 0.42f * s, 0.80f * s, 0.46f * s, 0.10f * s);
            p.startNewSubPath (x + 0.10f * s, y + 0.60f * s);  p.lineTo (x + 0.90f * s, y + 0.60f * s);
            p.startNewSubPath (x + 0.18f * s, y + 0.10f * s);  p.lineTo (x + 0.68f * s, y + 0.40f * s);
            p.startNewSubPath (x + 0.82f * s, y + 0.10f * s);  p.lineTo (x + 0.32f * s, y + 0.40f * s);
            g.strokePath (p, stroke);
            break;
        case 16:  // phone (handset)
            p.startNewSubPath (x + 0.20f * s, y + 0.14f * s);
            p.lineTo (x + 0.36f * s, y + 0.14f * s);
            p.lineTo (x + 0.42f * s, y + 0.34f * s);
            p.lineTo (x + 0.32f * s, y + 0.44f * s);
            p.quadraticTo (x + 0.42f * s, y + 0.60f * s, x + 0.56f * s, y + 0.68f * s);
            p.lineTo (x + 0.66f * s, y + 0.58f * s);
            p.lineTo (x + 0.86f * s, y + 0.64f * s);
            p.lineTo (x + 0.86f * s, y + 0.80f * s);
            p.quadraticTo (x + 0.42f * s, y + 0.92f * s, x + 0.14f * s, y + 0.26f * s);
            p.closeSubPath();
            g.strokePath (p, stroke);
            break;
        case 17:  // desktop (monitor screen + stand)
            p.addRoundedRectangle (x + 0.08f * s, y + 0.12f * s, 0.84f * s, 0.56f * s, 0.08f * s);
            p.startNewSubPath (cx, y + 0.68f * s);             p.lineTo (cx, y + 0.88f * s);
            p.startNewSubPath (x + 0.28f * s, y + 0.88f * s);  p.lineTo (x + 0.72f * s, y + 0.88f * s);
            g.strokePath (p, stroke);
            break;
        case 18:  // cable (audio jack / virtual cable)
            p.startNewSubPath (x + 0.34f * s, y + 0.10f * s);  p.lineTo (x + 0.34f * s, y + 0.34f * s);
            p.startNewSubPath (x + 0.66f * s, y + 0.10f * s);  p.lineTo (x + 0.66f * s, y + 0.34f * s);
            p.addRoundedRectangle (x + 0.22f * s, y + 0.34f * s, 0.56f * s, 0.32f * s, 0.08f * s);
            p.startNewSubPath (cx, y + 0.66f * s);             p.lineTo (cx, y + 0.92f * s);
            g.strokePath (p, stroke);
            break;
        case 19:  // camera (video camera)
            p.addRoundedRectangle (x + 0.06f * s, y + 0.24f * s, 0.58f * s, 0.52f * s, 0.09f * s);
            p.startNewSubPath (x + 0.64f * s, y + 0.40f * s);
            p.lineTo (x + 0.92f * s, y + 0.26f * s);
            p.lineTo (x + 0.92f * s, y + 0.74f * s);
            p.lineTo (x + 0.64f * s, y + 0.60f * s);
            g.strokePath (p, stroke);
            break;
        case 20:  // podcast / waveform
        {
            static constexpr float heights[5] { 0.34f, 0.68f, 0.86f, 0.56f, 0.30f };
            for (int i = 0; i < 5; ++i)
            {
                const float bx = x + (0.14f + 0.18f * (float) i) * s;
                const float bh = heights[i] * s;
                p.startNewSubPath (bx, cy - bh * 0.5f);
                p.lineTo (bx, cy + bh * 0.5f);
            }
            g.strokePath (p, juce::PathStrokeType (juce::jmax (1.3f, s * 0.11f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            break;
        }
        case 21:  // alert (bell)
            p.startNewSubPath (x + 0.20f * s, y + 0.70f * s);
            p.lineTo (x + 0.26f * s, y + 0.42f * s);
            p.quadraticTo (cx, y + 0.08f * s, x + 0.74f * s, y + 0.42f * s);
            p.lineTo (x + 0.80f * s, y + 0.70f * s);
            p.closeSubPath();
            p.startNewSubPath (x + 0.40f * s, y + 0.84f * s);
            p.quadraticTo (cx, y + 0.94f * s, x + 0.60f * s, y + 0.84f * s);
            g.strokePath (p, stroke);
            break;
        case 22:  // radio (tuner + antenna)
            p.addRoundedRectangle (x + 0.08f * s, y + 0.36f * s, 0.84f * s, 0.52f * s, 0.09f * s);
            p.startNewSubPath (x + 0.24f * s, y + 0.36f * s);
            p.lineTo (x + 0.74f * s, y + 0.10f * s);
            g.strokePath (p, stroke);
            g.fillEllipse (x + 0.60f * s, y + 0.50f * s, 0.20f * s, 0.20f * s);
            g.fillRect (x + 0.18f * s, y + 0.52f * s, 0.28f * s, 0.08f * s);
            g.fillRect (x + 0.18f * s, y + 0.66f * s, 0.28f * s, 0.08f * s);
            break;
        case 23:  // star
            p.addStar ({ cx, cy + 0.02f * s }, 5, 0.20f * s, 0.46f * s, 0.0f);
            g.fillPath (p);
            break;
        case 24:  // bolt
            p.startNewSubPath (x + 0.58f * s, y + 0.04f * s);
            p.lineTo (x + 0.20f * s, y + 0.56f * s);
            p.lineTo (x + 0.48f * s, y + 0.56f * s);
            p.lineTo (x + 0.40f * s, y + 0.96f * s);
            p.lineTo (x + 0.80f * s, y + 0.42f * s);
            p.lineTo (x + 0.52f * s, y + 0.42f * s);
            p.closeSubPath();
            g.fillPath (p);
            break;
        case 25:  // heart
            p.startNewSubPath (cx, y + 0.90f * s);
            p.cubicTo (x - 0.10f * s, y + 0.45f * s, x + 0.22f * s, y + 0.02f * s, cx, y + 0.28f * s);
            p.cubicTo (x + 0.78f * s, y + 0.02f * s, x + 1.10f * s, y + 0.45f * s, cx, y + 0.90f * s);
            p.closeSubPath();
            g.fillPath (p);
            break;
        case 26:  // flame
            p.startNewSubPath (cx, y + 0.04f * s);
            p.cubicTo (x + 0.92f * s, y + 0.40f * s, x + 0.86f * s, y + 0.94f * s, cx, y + 0.94f * s);
            p.cubicTo (x + 0.14f * s, y + 0.94f * s, x + 0.10f * s, y + 0.52f * s, x + 0.34f * s, y + 0.34f * s);
            p.cubicTo (x + 0.34f * s, y + 0.50f * s, x + 0.42f * s, y + 0.56f * s, x + 0.46f * s, y + 0.56f * s);
            p.cubicTo (x + 0.40f * s, y + 0.36f * s, x + 0.44f * s, y + 0.18f * s, cx, y + 0.04f * s);
            p.closeSubPath();
            g.fillPath (p);
            break;
        case 27:  // robot (head, antenna, eyes)
            p.addRoundedRectangle (x + 0.14f * s, y + 0.30f * s, 0.72f * s, 0.56f * s, 0.12f * s);
            p.startNewSubPath (cx, y + 0.30f * s);  p.lineTo (cx, y + 0.12f * s);
            g.strokePath (p, stroke);
            g.fillEllipse (cx - 0.07f * s, y + 0.04f * s, 0.14f * s, 0.14f * s);
            g.fillEllipse (x + 0.30f * s, y + 0.48f * s, 0.14f * s, 0.14f * s);
            g.fillEllipse (x + 0.56f * s, y + 0.48f * s, 0.14f * s, 0.14f * s);
            break;
        case 28:  // laptop
            p.addRoundedRectangle (x + 0.18f * s, y + 0.18f * s, 0.64f * s, 0.46f * s, 0.06f * s);
            p.startNewSubPath (x + 0.04f * s, y + 0.80f * s);  p.lineTo (x + 0.96f * s, y + 0.80f * s);
            g.strokePath (p, stroke);
            break;
        case 29:  // film (clapper)
            p.addRoundedRectangle (x + 0.08f * s, y + 0.38f * s, 0.84f * s, 0.50f * s, 0.06f * s);
            p.startNewSubPath (x + 0.08f * s, y + 0.38f * s);  p.lineTo (x + 0.86f * s, y + 0.14f * s);
            p.startNewSubPath (x + 0.32f * s, y + 0.31f * s);  p.lineTo (x + 0.26f * s, y + 0.20f * s);
            p.startNewSubPath (x + 0.58f * s, y + 0.23f * s);  p.lineTo (x + 0.52f * s, y + 0.12f * s);
            g.strokePath (p, stroke);
            break;
        case 30:  // sliders (mixer)
            for (int i = 0; i < 3; ++i)
            {
                const float lx = x + (0.22f + 0.28f * (float) i) * s;
                p.startNewSubPath (lx, y + 0.08f * s);  p.lineTo (lx, y + 0.92f * s);
            }
            g.strokePath (p, stroke);
            for (int i = 0; i < 3; ++i)
            {
                static constexpr float capY[3] { 0.62f, 0.26f, 0.48f };
                g.fillRoundedRectangle (x + (0.12f + 0.28f * (float) i) * s, y + capY[i] * s, 0.20f * s, 0.14f * s, 0.04f * s);
            }
            break;
        case 31:  // moon
            p.addEllipse (x + 0.10f * s, y + 0.10f * s, 0.80f * s, 0.80f * s);
            p.addEllipse (x + 0.34f * s, y + 0.02f * s, 0.66f * s, 0.66f * s);
            p.setUsingNonZeroWinding (false);   // the disc minus the offset one: a crescent
            g.saveState();
            {
                juce::Path disc;
                disc.addEllipse (x + 0.10f * s, y + 0.10f * s, 0.80f * s, 0.80f * s);
                g.reduceClipRegion (disc);
            }
            g.fillPath (p);
            g.restoreState();
            break;
        case 32:  // sun
            g.fillEllipse (cx - 0.20f * s, cy - 0.20f * s, 0.40f * s, 0.40f * s);
            for (int i = 0; i < 8; ++i)
            {
                const float ang = (float) i * juce::MathConstants<float>::twoPi / 8.0f;
                p.startNewSubPath (cx + std::cos (ang) * 0.32f * s, cy + std::sin (ang) * 0.32f * s);
                p.lineTo (cx + std::cos (ang) * 0.46f * s, cy + std::sin (ang) * 0.46f * s);
            }
            g.strokePath (p, stroke);
            break;
        case 33:  // trophy
            p.startNewSubPath (x + 0.26f * s, y + 0.10f * s);
            p.lineTo (x + 0.74f * s, y + 0.10f * s);
            p.lineTo (x + 0.70f * s, y + 0.40f * s);
            p.quadraticTo (cx, y + 0.62f * s, x + 0.30f * s, y + 0.40f * s);
            p.closeSubPath();
            p.startNewSubPath (x + 0.26f * s, y + 0.18f * s);  p.quadraticTo (x + 0.06f * s, y + 0.18f * s, x + 0.28f * s, y + 0.38f * s);
            p.startNewSubPath (x + 0.74f * s, y + 0.18f * s);  p.quadraticTo (x + 0.94f * s, y + 0.18f * s, x + 0.72f * s, y + 0.38f * s);
            p.startNewSubPath (cx, y + 0.56f * s);  p.lineTo (cx, y + 0.76f * s);
            p.startNewSubPath (x + 0.30f * s, y + 0.88f * s);  p.lineTo (x + 0.70f * s, y + 0.88f * s);
            g.strokePath (p, stroke);
            break;
        case 34:  // smile
            p.addEllipse (x + 0.08f * s, y + 0.08f * s, 0.84f * s, 0.84f * s);
            p.addCentredArc (cx, cy, 0.24f * s, 0.24f * s, 0.0f, halfPi + 0.5f, halfPi * 3.0f - 0.5f, true);
            g.strokePath (p, stroke);
            g.fillEllipse (x + 0.32f * s, y + 0.32f * s, 0.10f * s, 0.12f * s);
            g.fillEllipse (x + 0.58f * s, y + 0.32f * s, 0.10f * s, 0.12f * s);
            break;
        case 35:  // flag
            p.startNewSubPath (x + 0.20f * s, y + 0.94f * s);  p.lineTo (x + 0.20f * s, y + 0.08f * s);
            g.strokePath (p, stroke);
            p.clear();
            p.startNewSubPath (x + 0.20f * s, y + 0.10f * s);
            p.quadraticTo (x + 0.50f * s, y + 0.00f * s, x + 0.56f * s, y + 0.14f * s);
            p.quadraticTo (x + 0.66f * s, y + 0.26f * s, x + 0.88f * s, y + 0.14f * s);
            p.lineTo (x + 0.88f * s, y + 0.52f * s);
            p.quadraticTo (x + 0.66f * s, y + 0.64f * s, x + 0.56f * s, y + 0.52f * s);
            p.quadraticTo (x + 0.50f * s, y + 0.38f * s, x + 0.20f * s, y + 0.48f * s);
            p.closeSubPath();
            g.fillPath (p);
            break;
        default:
            break;
    }
}

std::unique_ptr<juce::Drawable> StripIcons::makeDrawable (int icon)
{
    if (icon <= 0 || icon >= count)
        return nullptr;

    juce::Image img (juce::Image::ARGB, 32, 32, true);
    {
        juce::Graphics g (img);
        g.addTransform (juce::AffineTransform::scale (2.0f));
        const juce::Rectangle<float> chip (0.5f, 0.5f, 15.0f, 15.0f);
        g.setColour (juce::Colour (0xff26262d));
        g.fillRoundedRectangle (chip, 3.5f);
        g.setColour (juce::Colour (0xff585866));
        g.drawRoundedRectangle (chip.reduced (0.35f), 3.5f, 0.8f);
        StripIcons::draw (g, icon, chip.reduced (2.4f), juce::Colours::white);
    }
    auto d = std::make_unique<juce::DrawableImage>();
    d->setImage (img);
    return d;
}

TapeLabel::TapeLabel (bool canEdit) : editable (canEdit)
{
    label.setFont (Theme::ui (12.5f, true));
    label.setJustificationType (juce::Justification::centred);
    label.setInterceptsMouseClicks (false, false);
    label.onTextChange = [this] { if (onRename) onRename (label.getText().trim()); };
    addAndMakeVisible (label);

    if (editable)
    {
        label.setEditable (false, true, false);
        setWantsKeyboardFocus (true);
        makeClickable (*this);
        setTooltip ("Channel name. Double-click, or press Enter, to rename. Double-click the icon to change it.");
    }
    applyColours();
}

juce::Colour TapeLabel::barColour() const
{
    return barOverride.isTransparent() ? Theme::nameBarColour (colourIndex_) : barOverride;
}

void TapeLabel::applyColours()
{
    const auto& t = Theme::p();
    label.setColour (juce::Label::textColourId, Theme::textOn (barColour()));
    label.setColour (juce::Label::textWhenEditingColourId, t.text);
    label.setColour (juce::Label::backgroundWhenEditingColourId, t.well);
    label.setColour (juce::Label::outlineWhenEditingColourId, t.focus);
    label.setColour (juce::TextEditor::highlightColourId, t.accent.withAlpha (0.35f));
    label.setColour (juce::TextEditor::highlightedTextColourId, t.text);
    label.setColour (juce::CaretComponent::caretColourId, t.text);
}

void TapeLabel::setText (const juce::String& text)
{
    label.setText (text, juce::dontSendNotification);
    setTitle (text);
}

int TapeLabel::requiredWidth (const juce::String& text, int icon)
{
    const int textW = juce::GlyphArrangement::getStringWidthInt (Theme::ui (12.5f, true), text);
    return textW + (icon > 0 ? 44 : 10) + 14;
}

void TapeLabel::resized()
{
    // With an icon, the name moves right of it (and keeps the same margin on the right, so it stays centred).
    // A narrow plate (folded desk) drops the icon so the name has the room.
    const bool narrow = getWidth() < 90;
    label.setFont (Theme::ui (narrow ? 11.0f : 12.5f, true));
    label.setMinimumHorizontalScale (narrow ? 0.6f : 0.7f);
    label.setBounds (getLocalBounds().reduced (icon > 0 && ! narrow ? getHeight() - 2 : 3, 1));
}

// Name plate: a solid bar in the channel's colour at the bottom of the column (the colour
// is for finding a channel at a glance on a full desk; text picks black or white for contrast).
void TapeLabel::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    const auto bar = barColour();

    g.setColour (bar);
    g.fillRoundedRectangle (r, Theme::controlRadius);
    g.setColour (bar.darker (0.4f));
    g.drawRoundedRectangle (r.reduced (0.5f), Theme::controlRadius, 1.0f);

    if (icon > 0 && getWidth() >= 90)
        StripIcons::draw (g, icon, r.withWidth (r.getHeight()).reduced (r.getHeight() * 0.22f).translated (2.0f, 0.0f),
                          label.findColour (juce::Label::textColourId));

    if (hasKeyboardFocus (false))
        Theme::drawFocusRing (g, getLocalBounds().toFloat().expanded (0.0f), 3.0f);
}

bool TapeLabel::keyPressed (const juce::KeyPress& k)
{
    if (editable && (k == juce::KeyPress::returnKey || k == juce::KeyPress::F2Key))
    {
        label.showEditor();
        return true;
    }
    return false;
}

void TapeLabel::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        if (onContextMenu)
            onContextMenu();
        else if (editable)
            label.showEditor();
        return;
    }
    juce::Component::mouseDown (e);
}

void TapeLabel::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        return;
    const bool onIcon = icon > 0 && getWidth() >= 90 && e.x < getHeight();
    if (onIcon && onIconDoubleClick)
        onIconDoubleClick();
    else if (editable)
        label.showEditor();
}

//==============================================================================
// ChipButton

void ChipButton::setContent (const juce::String& newCaption, const juce::String& newText, bool isProblem, bool isWaiting,
                             const juce::String& tooltip)
{
    caption = newCaption;
    text = newText;
    problem = isProblem;
    waiting = isWaiting && ! isProblem;
    setTooltip (tooltip.isNotEmpty() ? tooltip
                                     : caption + ": " + text + (problem ? ". Click to choose another." : ". Click to change."));
    setDescription (caption + ": " + text);
    repaint();
}

void ChipButton::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto& t = Theme::p();
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    const float radius = juce::jmin (Theme::controlRadius, r.getHeight() * 0.35f);

    auto fill = t.selBg;
    if (isDown)             fill = fill.darker (0.10f);
    else if (isHighlighted) fill = t.dark ? t.selBg.brighter (0.14f) : t.selBg.darker (0.04f);
    g.setColour (fill);
    g.fillRoundedRectangle (r, radius);

    const auto border = problem ? t.mute : isHighlighted ? t.focus : t.controlEdge;
    g.setColour (border);
    g.drawRoundedRectangle (r, radius, problem ? 1.4f : 1.0f);

    auto content = getLocalBounds().reduced (7, 0);

    // Chevron (it opens a menu)
    auto chev = content.removeFromRight (10).toFloat().withSizeKeepingCentre (7.5f, 4.5f);
    juce::Path p;
    p.startNewSubPath (chev.getX(), chev.getY());
    p.lineTo (chev.getCentreX(), chev.getBottom());
    p.lineTo (chev.getRight(), chev.getY());
    g.setColour (isHighlighted ? t.text : t.textDim);
    g.strokePath (p, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    content.removeFromRight (5);

    if (caption.isNotEmpty())
    {
        const auto capFont = Theme::ui (10.0f, true).withExtraKerningFactor (0.03f);
        const int cw = juce::GlyphArrangement::getStringWidthInt (capFont, caption) + 8;
        auto badge = content.removeFromLeft (cw).withSizeKeepingCentre (cw, juce::jmin (15, content.getHeight() - 4)).toFloat();
        g.setColour (problem ? t.mute.withAlpha (0.20f)
                             : waiting ? t.accent.withAlpha (0.16f) : (t.dark ? t.raised.withAlpha (0.8f) : t.panel));
        g.fillRoundedRectangle (badge, 3.0f);
        g.setColour (problem ? (t.dark ? juce::Colour (0xffff8589) : t.mute)
                             : waiting ? (t.dark ? t.accent : t.accent.darker (0.35f)) : t.textDim);
        g.setFont (capFont);
        g.drawText (caption, badge, juce::Justification::centred);
        content.removeFromLeft (6);
    }

    g.setColour (waiting ? t.textDim : t.text);
    g.setFont (Theme::ui (12.0f));
    auto label = text;
    if (content.getWidth() < 95)
    {
        if (text == "Choose a source") label = "Choose";
        else if (text == "Output missing" || text == "Channel missing" || text.endsWith (" (unplugged)"))
            label = "Missing";
        else if (text.startsWith ("OpenMix Virtual (")) label = text.fromLastOccurrenceOf ("(", false, false).dropLastCharacters (1);
        else if (juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), text) * 0.82f > content.getWidth())
        {
            // Keep distinguishing device/pair suffixes visible. The accessible
            // description and tooltip still carry the full name.
            const auto tail = text.getLastCharacters (juce::jmin (4, text.length() / 2));
            for (int keep = juce::jmin (24, text.length() - tail.length() - 1); keep >= 1; --keep)
            {
                label = text.substring (0, keep) + juce::String::charToString (0x2026) + tail;
                if (juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), label) * 0.88f <= content.getWidth())
                    break;
            }
        }
    }
    g.drawFittedText (label, content, juce::Justification::centredLeft, 1, 0.82f);

    if (hasKeyboardFocus (false))
        Theme::drawFocusRing (g, getLocalBounds().toFloat(), radius);
}

//==============================================================================
// StripKey

void StripKey::mouseUp (const juce::MouseEvent& e)
{
    if (! isEnabled()) return;
    if (e.mods.isPopupMenu() && onSecondary != nullptr)
    {
        setState (juce::Button::buttonNormal);
        onSecondary();
        return;
    }
    juce::TextButton::mouseUp (e);
}

void StripKey::Glow::timerCallback()
{
    if (juce::Time::getMillisecondCounter() - k.glowStartMs > 260)
        stopTimer();
    k.repaint();
}

void StripKey::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    juce::TextButton::paintButton (g, isHighlighted, isDown);
    if (getToggleState() != lastToggle)
    {
        lastToggle = getToggleState();
        if (seen)
        {
            glowStartMs = juce::Time::getMillisecondCounter();
            glow.startTimerHz (60);
        }
    }
    seen = true;
    const auto since = juce::Time::getMillisecondCounter() - glowStartMs;
    if (! glow.isTimerRunning() || since > 260)
        return;
    const float a = 1.0f - (float) since / 260.0f;
    const auto c = findColour (getToggleState() ? juce::TextButton::buttonOnColourId : juce::TextButton::buttonColourId);
    g.setColour (c.brighter (0.6f).withAlpha (0.45f * a));
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 4.0f, 1.0f + 2.0f * a);
}

bool StripKey::keyPressed (const juce::KeyPress& k)
{
    if (! isEnabled()) return false;
    if (onSecondary != nullptr
        && (k.getKeyCode() == 'M' || k.getKeyCode() == 'm'
            || (k.isKeyCode (juce::KeyPress::returnKey) && k.getModifiers().isShiftDown())))
    {
        onSecondary();
        return true;
    }

    if (onSpace != nullptr && k.isKeyCode (juce::KeyPress::spaceKey))
    {
        onSpace();
        return true;
    }

    return juce::TextButton::keyPressed (k);
}

//==============================================================================
// MenuDotsButton

void MenuDotsButton::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto& t = Theme::p();
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    const float radius = juce::jmin (Theme::controlRadius, r.getHeight() * 0.35f);
    const bool compactIcon = r.getHeight() <= 20.0f;

    if (! compactIcon || isHighlighted || isDown)
    {
        auto fill = isDown ? (t.dark ? juce::Colour (0xff2b2b32) : juce::Colour (0xffdcdce2))
                  : isHighlighted ? (t.dark ? juce::Colour (0xff4a4a55) : juce::Colours::white)
                                  : (t.dark ? juce::Colour (0xff3c3c45) : juce::Colour (0xffefeff3));
        g.setColour (fill);
        g.fillRoundedRectangle (r, radius);
        g.setColour (t.line.interpolatedWith (t.controlEdge, isHighlighted ? 0.75f : 0.35f));
        g.drawRoundedRectangle (r, radius, 1.0f);
    }

    if (getToggleState())
    {
        const auto x = r.getCentreX(), y = r.getCentreY();
        g.setColour (t.accent);
        g.drawRoundedRectangle (x - 2.7f, y - 5.0f, 5.4f, 7.0f, 2.5f, 1.4f);
        g.fillRoundedRectangle (x - 4.6f, y - 1.0f, 9.2f, 6.0f, 1.2f);
        return;
    }
    g.setColour (isHighlighted ? t.text : t.textDim);
    const float step = compactIcon ? 4.2f : 5.0f;
    for (int i = -1; i <= 1; ++i)
        g.fillEllipse (r.getCentreX() + (float) i * step - 1.4f, r.getCentreY() - 1.4f, 2.8f, 2.8f);

    if (hasKeyboardFocus (false))
        Theme::drawFocusRing (g, getLocalBounds().toFloat(), radius);
}

//==============================================================================
// PluginSlotRow

PluginSlotRow::PluginSlotRow()
{
    setWantsKeyboardFocus (true);
    makeClickable (*this);
}

void PluginSlotRow::setState (State newState, const juce::String& newName, bool isBypassed, bool isFaulted,
                              int latency, double sampleRate, int mixPercent, const juce::String& newAbTag)
{
    state = newState;
    mixText = mixPercent < 100 ? juce::String (mixPercent) + "%" : juce::String();
    abTag = newAbTag;
    name = newName;
    bypassed = isBypassed;
    faulted = isFaulted;
    latencyText = latency > 0 && sampleRate > 0 ? juce::String (1000.0 * latency / sampleRate, 1) + " ms" : juce::String();

    switch (state)
    {
        case State::Empty:
            setTitle ("Add plugin");
            setTooltip ("Add a plugin to this strip (Enter).");
            break;
        case State::Loading:
            setTitle ("Loading " + name);
            setTooltip ("Loading " + name + "...");
            break;
        case State::Loaded:
            setTitle (name + (faulted ? ", stopped" : bypassed ? ", bypassed" : ", on"));
            setTooltip (faulted ? name + " produced invalid audio and was stopped. Click the lamp (or press Space) to try it again."
                                : name + ". Click to open its window (Enter). Lamp: bypass (Space). Drag to reorder (Alt+Up/Down). "
                                  "Dots: more options (M). Delete removes it.");
            break;
    }
    repaint();
}

juce::Rectangle<float> PluginSlotRow::powerArea() const
{
    return juce::Rectangle<float> (9.0f, 9.0f).withCentre ({ 13.0f, (float) getHeight() * 0.5f });
}

PluginSlotRow::Zone PluginSlotRow::zoneAt (juce::Point<int> p) const
{
    if (state != State::Loaded)    return state == State::Empty ? Zone::Main : Zone::None;
    if (p.x < 26)                  return Zone::Power;
    if (p.x > getWidth() - 26)     return Zone::Menu;
    return Zone::Main;
}

void PluginSlotRow::mouseMove (const juce::MouseEvent& e)
{
    const auto z = zoneAt (e.getPosition());
    if (z != hover) { hover = z; repaint(); }
}

void PluginSlotRow::mouseExit (const juce::MouseEvent&)
{
    hover = Zone::None;
    repaint();
}

void PluginSlotRow::mouseDown (const juce::MouseEvent&)
{
    dragging = false;
}

void PluginSlotRow::mouseDrag (const juce::MouseEvent& e)
{
    if (! isEnabled()) return;
    if (state != State::Loaded || zoneAt (e.getMouseDownPosition()) != Zone::Main)
        return;

    if (! dragging && e.getDistanceFromDragStart() > 6)
        dragging = true;

    if (dragging && onDragTo)
        onDragTo (e.getScreenY());
}

void PluginSlotRow::mouseUp (const juce::MouseEvent& e)
{
    if (! isEnabled()) return;
    if (dragging)
    {
        dragging = false;
        if (onDragEnd) onDragEnd();
        return;
    }

    if (! getLocalBounds().contains (e.getPosition()))
        return;

    if (e.mods.isPopupMenu() && state == State::Loaded) { if (onMenu) onMenu(); return; }

    switch (zoneAt (e.getPosition()))
    {
        case Zone::Power: if (onBypass) onBypass(); break;
        case Zone::Menu:  if (onMenu) onMenu(); break;
        case Zone::Main:  if (onMain) onMain(); break;
        case Zone::None:  break;
    }
}

bool PluginSlotRow::keyPressed (const juce::KeyPress& k)
{
    if (! isEnabled()) return false;
    if (state == State::Loading)
        return false;

    if (k == juce::KeyPress::returnKey)                          { if (onMain) onMain(); return true; }
    if (state != State::Loaded)                                  return false;

    if (k == juce::KeyPress::spaceKey)                           { if (onBypass) onBypass(); return true; }
    if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) { if (onRemove) onRemove(); return true; }
    if (k.getKeyCode() == 'M' || k.getKeyCode() == 'm' || k.getKeyCode() == juce::KeyPress::F10Key)
    {
        if (onMenu) onMenu();
        return true;
    }
    if (k.getModifiers().isAltDown() && k.isKeyCode (juce::KeyPress::upKey))   { if (onMove) onMove (-1); return true; }
    if (k.getModifiers().isAltDown() && k.isKeyCode (juce::KeyPress::downKey)) { if (onMove) onMove (1); return true; }
    return false;
}

void PluginSlotRow::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    auto r = getLocalBounds().toFloat().reduced (0.5f);

    if (state == State::Empty)
    {
        // Empty slot: recessed selector well, dashed outline, "+ Add plugin"
        const bool hot = hover != Zone::None;
        g.setColour (hot ? t.raised : t.well);
        g.fillRoundedRectangle (r, Theme::controlRadius);
        juce::Path outline, dashed;
        outline.addRoundedRectangle (r, Theme::controlRadius);
        const float dashes[] { 4.0f, 3.0f };
        juce::PathStrokeType (1.0f).createDashedStroke (dashed, outline, dashes, 2);
        g.setColour (hot ? t.controlEdge : t.line);
        g.fillPath (dashed);

        g.setColour (hot ? t.text : t.textFaint);
        g.setFont (Theme::ui (12.0f).italicised());
        g.drawText ("+  Add plugin", r, juce::Justification::centred);
    }
    else
    {
        auto fill = t.selBg;
        if (hover == Zone::Main || dragging) fill = t.dark ? fill.brighter (0.10f) : fill.darker (0.04f);
        g.setColour (fill);
        g.fillRoundedRectangle (r, Theme::controlRadius);
        g.setColour (faulted ? t.mute : t.controlEdge);
        g.drawRoundedRectangle (r, Theme::controlRadius, faulted ? 1.5f : 1.0f);

        auto nameArea = r.withTrimmedLeft (26.0f).withTrimmedRight (state == State::Loaded ? 26.0f : 6.0f);

        if (state == State::Loading)
        {
            g.setColour (t.textDim);
            g.setFont (Theme::ui (12.0f).italicised());
            g.drawText ("Loading " + name + "...", nameArea, juce::Justification::centredLeft, true);
        }
        else
        {
            // Lamp: lit = plugin on, dark = bypassed, red = stopped after invalid audio.
            OpenMixLookAndFeel::drawLamp (g, powerArea(), ! bypassed || faulted, faulted ? t.mute : t.accent);
            if (hover == Zone::Power)
            {
                g.setColour (t.text);
                g.drawRoundedRectangle (powerArea().expanded (2.5f), 2.0f, 1.0f);
            }

            g.setFont (Theme::mono (10.5f));
            g.setColour (t.textFaint);
            if (latencyText.isNotEmpty() && ! faulted && nameArea.getWidth() > 100)
                g.drawText (latencyText, nameArea.removeFromRight (48.0f), juce::Justification::centredRight);
            if (mixText.isNotEmpty() && ! faulted && nameArea.getWidth() > 80)
                g.drawText (mixText, nameArea.removeFromRight (34.0f), juce::Justification::centredRight);

            g.setColour (faulted || bypassed ? t.textDim : t.text);
            g.setFont (Theme::ui (12.0f));
            const auto shown = faulted ? name + " (stopped)" : abTag.isNotEmpty() ? name + " (" + abTag + ")" : name;
            g.drawText (shown, nameArea, juce::Justification::centredLeft, true);

            // Menu dots
            const float mx = r.getRight() - 13.0f;
            g.setColour (hover == Zone::Menu ? t.text : t.textDim);
            for (int i = -1; i <= 1; ++i)
                g.fillEllipse (mx - 1.5f, r.getCentreY() + (float) i * 4.5f - 1.5f, 3.0f, 3.0f);
        }
    }

    if (hasKeyboardFocus (false))
        Theme::drawFocusRing (g, getLocalBounds().toFloat());
}
