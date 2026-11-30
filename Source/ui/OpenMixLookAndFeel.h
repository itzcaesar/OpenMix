#pragma once

#include <JuceHeader.h>

// Hardware-desk look for every JUCE control, driven by the active Theme palette.
// Buttons become "lamp" buttons (LED square + label) when their "lamp" property is set:
//   button.getProperties().set ("lamp", "accent")   // amber lamp (sends, modes)
//   button.getProperties().set ("lamp", "mute")     // red lamp (mute)
class OpenMixLookAndFeel : public juce::LookAndFeel_V4
{
public:
    OpenMixLookAndFeel();

    // Re-reads Theme::p(); call after Theme::setDark(), then repaint.
    void applyPalette();

    juce::Typeface::Ptr getTypefaceForFont (const juce::Font&) override;

    juce::Button* createDocumentWindowButton (int buttonType) override;
    void positionDocumentWindowButtons (juce::DocumentWindow&, int, int, int, int,
                                        juce::Button*, juce::Button*, juce::Button*, bool) override;
    void drawDocumentWindowTitleBar (juce::DocumentWindow&, juce::Graphics&, int, int, int, int,
                                     const juce::Image*, bool) override;

    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour& backgroundColour,
                               bool isHighlighted, bool isDown) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool isHighlighted, bool isDown) override;

    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool isHighlighted, bool isDown) override;
    void drawTickBox (juce::Graphics&, juce::Component&, float x, float y, float w, float h,
                      bool ticked, bool isEnabled, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void drawComboBox (juce::Graphics&, int width, int height, bool isButtonDown,
                       int buttonX, int buttonY, int buttonW, int buttonH, juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    void fillTextEditorBackground (juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawTextEditorOutline (juce::Graphics&, int width, int height, juce::TextEditor&) override;

    void drawAlertBox (juce::Graphics&, juce::AlertWindow&, const juce::Rectangle<int>& textArea, juce::TextLayout&) override;
    int getAlertWindowButtonHeight() override;
    std::unique_ptr<juce::AlertWindow> createAlertWindowForOptions (const juce::MessageBoxOptions&) override;
    juce::Font getAlertWindowTitleFont() override;
    juce::Font getAlertWindowMessageFont() override;
    juce::Font getAlertWindowFont() override;

    int getDefaultScrollbarWidth() override;
    void drawScrollbar (juce::Graphics&, juce::ScrollBar&, int x, int y, int width, int height,
                        bool isScrollbarVertical, int thumbStartPosition, int thumbSize,
                        bool isMouseOver, bool isMouseDown) override;

    void drawBubble (juce::Graphics&, juce::BubbleComponent&, const juce::Point<float>& tip,
                     const juce::Rectangle<float>& body) override;

    void drawPopupMenuBackground (juce::Graphics&, int width, int height) override;
    void drawPopupMenuItem (juce::Graphics&, const juce::Rectangle<int>& area,
                            bool isSeparator, bool isActive, bool isHighlighted, bool isTicked, bool hasSubMenu,
                            const juce::String& text, const juce::String& shortcutKeyText,
                            const juce::Drawable* icon, const juce::Colour* textColour) override;
    void drawPopupMenuSectionHeader (juce::Graphics&, const juce::Rectangle<int>& area,
                                     const juce::String& sectionName) override;
    void getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int standardMenuItemHeight,
                                    int& idealWidth, int& idealHeight) override;

    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height,
                           float sliderPos, float startAngle, float endAngle, juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    juce::Label* createSliderTextBox (juce::Slider&) override;

    void drawCallOutBoxBackground (juce::CallOutBox&, juce::Graphics&, const juce::Path&, juce::Image&) override;
    juce::Font getLabelFont (juce::Label&) override;
    juce::Font getPopupMenuFont() override;
    void drawTooltip (juce::Graphics&, const juce::String& text, int width, int height) override;
    juce::Rectangle<int> getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos,
                                           juce::Rectangle<int> parentArea) override;

    static void drawLamp (juce::Graphics&, juce::Rectangle<float> area, bool on, juce::Colour lampColour);

    // Window buttons, one design for the main window's header and every dialog's title bar:
    // a 34 x 26 key, flat until hovered (raised fill, rounded like the other keys), red on
    // hover for close; thin 10 px glyphs. kind: 0 = minimise, 1 = maximise, 2 = close.
    static constexpr int windowButtonW = 34, windowButtonH = 26;
    static void drawWindowButton (juce::Graphics&, juce::Rectangle<float> bounds, int kind, bool maximised,
                                  bool highlighted, bool down, bool focused);
};
