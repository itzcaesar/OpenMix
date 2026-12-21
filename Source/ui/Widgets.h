#pragma once

#include <JuceHeader.h>

// Shared controls for the mixer UI. All colours come from Theme::p() at paint time.

void makeLamp (juce::TextButton&, const char* kind);      // "accent", "mute" or "key"
void makeButtonVariant (juce::Button&, const char* variant); // "primary", "danger" or "subtle"
void makeClickable (juce::Component&);                    // pointing-hand cursor (R-39)

// Pop-over to type an exact numeric value (Enter applies, Escape cancels, optional Reset restores default).
void showCustomValuePopup (juce::Component* anchor,
                           juce::Rectangle<int> targetScreenBounds,
                           const juce::String& title,
                           const juce::String& initialText,
                           const juce::String& rangeHint,
                           std::function<void (const juce::String&)> onApply,
                           std::function<void()> onReset = {});

// Pop-over colour wheel + hex/RGB selector for custom strip and bus name-plate colours.
void showColourPickerPopup (juce::Component& anchor,
                            juce::Colour initialColour,
                            std::function<void (juce::Colour)> onColourChanged);

// Grid of every StripIcons icon with a search box, as a call-out beside anchor.
void showIconBrowserPopup (juce::Component& anchor, int currentIcon, std::function<void (int)> onIconPicked);
std::unique_ptr<juce::Component> makeIconBrowser (int currentIcon, std::function<void (int)> onIconPicked);

std::unique_ptr<juce::Drawable> makeColourSwatchDrawable (juce::Colour colour);

//==============================================================================
// Stereo LED-ladder meter with peak hold and a latching clip lamp (click or Enter resets it).
// The thin bar inside each ladder is the RMS level: peak shows transients, RMS shows how
// loud the signal actually sounds.
class LevelMeter : public juce::Component, public juce::SettableTooltipClient
{
public:
    LevelMeter (std::atomic<float>& l, std::atomic<float>& r,
                std::atomic<float>& rmsL, std::atomic<float>& rmsR);
    void tick();
    float getPeakHoldDb() const;   // louder channel's held peak, -100 when silent
    float getRmsDb() const;        // louder channel's RMS, -100 when silent
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override  { resetClip(); }
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override      { repaint(); }
    void focusLost (FocusChangeType) override        { repaint(); }

private:
    struct Channel { float level = 0.0f, hold = 0.0f, rms = 0.0f; int holdFrames = 0; };
    void update (Channel&, float peak, float rms);
    void resetClip() { clipped = false; left.hold = right.hold = 0.0f; left.holdFrames = right.holdFrames = 0; repaint(); }
    void drawLadder (juce::Graphics&, juce::Rectangle<float>, const Channel&);

    std::atomic<float>& peakL;
    std::atomic<float>& peakR;
    std::atomic<float>& rmsL;
    std::atomic<float>& rmsR;
    Channel left, right;
    bool clipped = false;
    juce::uint32 clipAtMs = 0;   // when the lamp latched: it flashes for a moment
    bool lastClipped = false, lastFlashing = false;
};

//==============================================================================
// Slider with console-style keyboard steps: Up/Down 1 dB (Shift 0.1), PageUp/PageDown 6 dB,
// Home = 0 dB. JUCE's default step (the 0.1 dB interval) is too fine to be usable.
class DbSlider : public juce::Slider
{
public:
    using juce::Slider::Slider;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void showCustomValueEditor();

    // While dragged: a value bubble beside the control (DeskEvents::valueBubble), and with
    // snapHome a drag passing within 0.5 of homeValue sticks to it (0 dB on faders).
    double snapValue (double v, juce::Slider::DragMode m) override
    {
        return snapHome && m != notDragging && std::abs (v - homeValue) < 0.5 ? homeValue : v;
    }
    void startedDragging() override;
    void stoppedDragging() override;
    void valueChanged() override;
    bool snapHome = false;

    // Keyboard steps (Shift = keyStep / 10) and the Home value. Defaults suit dB controls.
    double keyStep = 1.0, pageStep = 6.0, homeValue = 0.0;
    juce::String customRangeHint;
    std::function<void (const juce::String&)> onCustomText;
};

//==============================================================================
// Compact GP Mix-Lite style pan knob: one rotary control that supports both
// Balance (single L/R knob) and Stereo Pan / Dual (independent draggable L and R
// endpoint dots on the ring, plus dragging the center shifts the whole stereo image).
class PanKnob : public juce::Component, public juce::SettableTooltipClient
{
public:
    PanKnob();

    void setState (int mode, int law, double balancePct, double leftPct, double rightPct);
    int getMode() const noexcept       { return mode; }
    int getLaw() const noexcept        { return law; }
    double getBalance() const noexcept { return balance; }
    double getLeft() const noexcept    { return left; }
    double getRight() const noexcept   { return right; }
    bool isDraggingAny() const noexcept { return dragTarget != None; }

    void showMenu();
    void showSliders();
    void showValueEditor();
    void resetAll();

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool keyPressed (const juce::KeyPress&) override;

    // Fired on any user edit; StripView writes to ChannelStrip and propagates to selected strips.
    std::function<void (int mode, int law, double balancePct, double leftPct, double rightPct)> onChange;

private:
    enum Target { None, Center, LeftDot, RightDot };
    static constexpr float startAngle = -2.3561945f;   // -135 deg
    static constexpr float endAngle   =  2.3561945f;   // +135 deg

    juce::Point<float> knobCentre() const noexcept;
    float ringRadius() const noexcept;
    float capRadius() const noexcept;
    static float valueToAngle (double pct) noexcept;
    juce::Point<float> dotPos (double pct) const noexcept;
    Target hitTarget (juce::Point<float> p) const noexcept;
    void notify();
    void showBubble() const;
    static juce::String formatPan (double pct);

    int mode = 1;       // 0 = Balance, 1 = Dual (Stereo Pan)
    int law = 0;        // 0 = -3 dB, 1 = -4.5 dB, 2 = -6 dB
    double balance = 0.0, left = -100.0, right = 100.0;
    double dragStartBal = 0.0, dragStartL = -100.0, dragStartR = 100.0;
    juce::Point<float> dragStartPos;
    Target dragTarget = None, hoverTarget = None;
};

//==============================================================================
// Fader + printed dB scale + meter, the bottom of every strip and bus.
class FaderSection : public juce::Component
{
public:
    FaderSection (std::atomic<float>& peakL, std::atomic<float>& peakR,
                  std::atomic<float>& rmsL, std::atomic<float>& rmsR, const juce::String& ownerName);
    void resized() override;
    void paint (juce::Graphics&) override;
    void tick();

    static constexpr int preferredWidth = 104;   // scale, fader, gap, meter

    DbSlider fader { juce::Slider::LinearVertical, juce::Slider::TextBoxAbove };
    LevelMeter meter;

private:
    juce::Rectangle<int> peakArea;   // held-peak readout above the meter
    juce::String peakText;
};

//==============================================================================
// Scribble strip: the channel name on a piece of tape. Double-click, Enter or F2 to rename.
// Small line icons for the strips' name plates, drawn in code. 0 is "none".
namespace StripIcons
{
    constexpr int count = 36;
    const char* name (int icon);
    void draw (juce::Graphics&, int icon, juce::Rectangle<float> area, juce::Colour);
    std::unique_ptr<juce::Drawable> makeDrawable (int icon);
}

class TapeLabel : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit TapeLabel (bool editable);
    void setText (const juce::String&);
    static int requiredWidth (const juce::String& text, int icon = 0);
    void setTapeColour (int colourIndex)          { barOverride = {}; colourIndex_ = colourIndex; applyColours(); repaint(); }
    void setBarColour (juce::Colour c)            { barOverride = c; applyColours(); repaint(); }   // buses: custom or default colour
    void setIcon (int newIcon)                    { if (icon != newIcon) { icon = newIcon; resized(); repaint(); } }
    juce::String getText() const { return label.getText(); }
    void showInlineEditor() { if (editable) label.showEditor(); }
    std::function<void (const juce::String&)> onRename;
    std::function<void()> onContextMenu;
    std::function<void()> onIconDoubleClick;   // double-click on the icon (rename stays on the rest of the plate)

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override   { repaint(); }
    void lookAndFeelChanged() override          { applyColours(); }

private:
    void applyColours();
    juce::Colour barColour() const;
    juce::Label label;
    juce::Colour barOverride;   // transparent = use the colour index
    bool editable;
    int colourIndex_ = 0;
    int icon = 0;
};

//==============================================================================
// Picker button: small caption ("MAIN", "APP"), value text, chevron. Shows a warning edge
// plus text when its target is missing, never colour alone.
class ChipButton : public juce::Button
{
public:
    ChipButton() : juce::Button ({}) { makeClickable (*this); }
    // problem: red, something is broken. waiting: amber caption, dim text, nothing to fix yet
    // (e.g. an app source whose app is closed; it connects by itself when the app plays).
    void setContent (const juce::String& caption, const juce::String& text, bool problem, bool waiting = false,
                     const juce::String& tooltip = {});
    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    juce::String caption, text;
    bool problem = false, waiting = false;
};

//==============================================================================
// A strip key (lamp or lit-key style) with a second action: right-click, M or Shift+Enter.
// onSpace, when set, replaces the normal click for the Space key (e.g. "toggle without opening").
class StripKey : public juce::TextButton
{
public:
    using juce::TextButton::TextButton;
    std::function<void()> onSecondary, onSpace;

    void mouseUp (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    // A short glow when the key is switched on or off (by a click, a scene or the phone).
    struct Glow : juce::Timer { StripKey& k; explicit Glow (StripKey& o) : k (o) {} void timerCallback() override; };
    Glow glow { *this };
    bool lastToggle = false, seen = false;
    juce::uint32 glowStartMs = 0;
};

//==============================================================================
// Three-dot menu button (strip and bus options).
class MenuDotsButton : public juce::Button
{
public:
    MenuDotsButton() : juce::Button ({}) { makeClickable (*this); }
    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;
};

//==============================================================================
// One row of the insert list. States: empty ("Add plugin"), loading, loaded (on / bypassed),
// stopped (the plugin produced invalid audio). Keyboard: Enter open/add, Space bypass,
// Delete remove, Alt+Up/Down move, M or the context-menu key for the menu.
class PluginSlotRow : public juce::Component, public juce::SettableTooltipClient
{
public:
    enum class State { Empty, Loading, Loaded };

    PluginSlotRow();
    void setState (State, const juce::String& name, bool bypassed, bool faulted, int latencySamples, double sampleRate,
                   int mixPercent = 100, const juce::String& abTag = {});
    State getState() const noexcept { return state; }

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override   { repaint(); }

    std::function<void()> onMain, onBypass, onMenu, onRemove;
    std::function<void (int delta)> onMove;                 // keyboard move
    std::function<void (int screenY)> onDragTo;             // mouse drag, live
    std::function<void()> onDragEnd;

private:
    enum class Zone { None, Power, Main, Menu };
    Zone zoneAt (juce::Point<int>) const;
    juce::Rectangle<float> powerArea() const;

    State state = State::Empty;
    juce::String name;
    bool bypassed = false, faulted = false, dragging = false;
    juce::String latencyText, mixText, abTag;
    Zone hover = Zone::None;
};
