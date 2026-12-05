#include "ui/SoundboardPanel.h"
#include "ui/Theme.h"
#include "ui/OpenMixLookAndFeel.h"

// Pad colours (the bar along the bottom of a loaded pad). A pad without its own colour takes
// one by position.
static constexpr juce::uint32 padAccents[] {
    0xfff0a23b, 0xffe5484d, 0xff3ec46d, 0xff5b9ef0,
    0xffefb3c6, 0xfff3d36b, 0xffa7d7a0, 0xff8f8f9a
};
static const char* const padColourNames[] { "Orange", "Red", "Green", "Blue", "Pink", "Yellow", "Sage", "Grey" };
static const char* const modeNames[] { "Play once", "Restart", "Loop", "Hold to play" };
static const char* const modeShort[] { "", "Restart", "Loop", "Hold" };
static const char* const pageNames[] { "A", "B", "C", "D" };

static bool isAudioFile (const juce::String& path)
{
    return juce::File (path).hasFileExtension ("wav;mp3;flac;ogg;aif;aiff");
}

//==============================================================================
// One pad: a button with the sound's name and length, lit while it plays, with a progress bar.
// It fires on mouse down (a soundboard should be instant); letting go ends a Hold pad.

class SoundboardPanel::Pad : public juce::Button
{
public:
    Pad() : juce::Button ({})
    {
        makeClickable (*this);
        setWantsKeyboardFocus (true);
        setTriggeredOnMouseDown (true);
    }

    std::function<void()> onSecondary, onRelease;
    int index = 0;
    juce::String name;
    double seconds = 0.0;
    int mode = Soundboard::OneShot, colour = -1;
    float volumeDb = 0.0f, progress = 0.0f;
    bool playing = false;

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;   // right-click opens the menu on mouse up instead of playing
        juce::Button::mouseDown (e);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            setState (buttonNormal);
            if (onSecondary) onSecondary();
            return;
        }
        juce::Button::mouseUp (e);
        if (onRelease) onRelease();
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if ((k.getKeyCode() == 'M' || k.getKeyCode() == 'm') && onSecondary) { onSecondary(); return true; }
        return juce::Button::keyPressed (k);
    }

    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        const auto& t = Theme::p();
        auto r = getLocalBounds().toFloat().reduced (0.5f);
        const bool empty = name.isEmpty();
        const int key = (index % Soundboard::padsPerPage + 1) % 10;   // 1-9, then 0
        const auto padColour = juce::Colour (padAccents[(size_t) (colour >= 0 ? colour % 8 : index % 8)]);

        if (empty)
        {
            auto fill = t.well;
            if (down)             fill = fill.darker (0.12f);
            else if (highlighted) fill = t.dark ? fill.brighter (0.08f) : fill.darker (0.04f);
            g.setColour (fill);
            g.fillRoundedRectangle (r, Theme::controlRadius);
            g.setColour (highlighted ? t.controlEdge : t.line);
            g.drawRoundedRectangle (r, Theme::controlRadius, 1.0f);

            auto inner = getLocalBounds().reduced (8, 6);
            g.setColour (t.textFaint);
            g.setFont (Theme::mono (10.5f));
            g.drawText (juce::String (key), inner.removeFromTop (14), juce::Justification::centredRight);
            g.setColour (highlighted ? t.text : t.textDim);
            g.setFont (Theme::ui (12.0f));
            g.drawText ("+ Load", inner, juce::Justification::centred);
        }
        else
        {
            auto fill = playing ? t.accent : t.selBg;
            if (down)                          fill = fill.darker (0.12f);
            else if (highlighted && ! playing) fill = t.dark ? fill.brighter (0.10f) : fill.darker (0.04f);

            g.setColour (fill);
            g.fillRoundedRectangle (r, Theme::controlRadius);

            // Bottom bar: the pad's colour, or how far it has played while it plays.
            auto stripeArea = r.withTop (r.getBottom() - 4.0f);
            juce::Path stripe;
            stripe.addRoundedRectangle (stripeArea.getX(), stripeArea.getY(), stripeArea.getWidth(), stripeArea.getHeight(),
                                        Theme::controlRadius, Theme::controlRadius, false, false, true, true);
            if (playing)
            {
                g.setColour (t.onAccent.withAlpha (0.28f));
                g.fillPath (stripe);
                g.saveState();
                g.reduceClipRegion (stripeArea.withWidth (stripeArea.getWidth() * juce::jlimit (0.0f, 1.0f, progress)).toNearestInt());
                g.setColour (t.onAccent);
                g.fillPath (stripe);
                g.restoreState();
            }
            else
            {
                g.setColour (padColour);
                g.fillPath (stripe);
            }

            g.setColour (playing ? t.accentEdge : t.controlEdge);
            g.drawRoundedRectangle (r, Theme::controlRadius, playing ? 1.5f : 1.0f);

            auto inner = getLocalBounds().reduced (8, 5).withTrimmedBottom (4);
            g.setColour (playing ? t.onAccent : t.text);
            g.setFont (Theme::ui (12.0f, true));
            g.drawFittedText (name, inner.removeFromTop (juce::jmax (14, inner.getHeight() - 14)),
                              juce::Justification::centredLeft, 2, 0.85f);

            juce::String detail = juce::String (seconds, 1) + " s";
            if (mode != Soundboard::OneShot) detail << juce::String::fromUTF8 (" \xc2\xb7 ") << modeShort[mode];
            if (std::abs (volumeDb) >= 0.05f) detail << juce::String::fromUTF8 (" \xc2\xb7 ") << (volumeDb > 0 ? "+" : "") << juce::String (volumeDb, 1) << " dB";
            detail << juce::String::fromUTF8 (" \xc2\xb7 Key ") << key;
            g.setColour (playing ? t.onAccent.withAlpha (0.8f) : t.textFaint);
            g.setFont (Theme::mono (10.0f));
            g.drawFittedText (detail, inner, juce::Justification::centredLeft, 1, 0.8f);
        }

        if (hasKeyboardFocus (false))
            Theme::drawFocusRing (g, getLocalBounds().toFloat());
    }
};

//==============================================================================

SoundboardPanel::SoundboardPanel (MixerEngine& e)
    : engine (e), board (e.getSoundboard()),
      meter (e.getSoundboard().peakL, e.getSoundboard().peakR,
             e.getSoundboard().rmsL, e.getSoundboard().rmsR)
{
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    setWantsKeyboardFocus (true);

    tape.setText ("Soundboard");
    addAndMakeVisible (tape);

    for (int slot = 0; slot < Soundboard::padsPerPage; ++slot)
    {
        auto pad = std::make_unique<Pad>();
        auto* p = pad.get();
        pad->onClick = [this, p]
        {
            if (board.getPadInfo (p->index).file.isEmpty())
                loadPad (p->index);
            else
                board.trigger (p->index);
        };
        pad->onRelease = [this, p] { board.release (p->index); };
        pad->onSecondary = [this, p] { showPadMenu (p->index); };
        addAndMakeVisible (*pad);
        pads.push_back (std::move (pad));
    }

    for (int pg = 0; pg < (int) pageButtons.size(); ++pg)
    {
        auto& btn = pageButtons[(size_t) pg];
        btn.setButtonText (pageNames[pg]);
        makeLamp (btn, "key");
        btn.setTitle ("Soundboard page " + juce::String (pageNames[pg]));
        btn.setTooltip ("Page " + juce::String (pageNames[pg]) + ": pads " + juce::String (pg * Soundboard::padsPerPage + 1) + "-"
                        + juce::String ((pg + 1) * Soundboard::padsPerPage) + ". Keys 1-9 and 0 play the page shown.");
        btn.onClick = [this, pg] { setPage (pg); };
        addAndMakeVisible (btn);
    }

    volume.setRange (-60.0, 12.0, 0.1);
    volume.setSkewFactorFromMidPoint (-12.0);
    volume.setDoubleClickReturnValue (true, 0.0);
    volume.setTextBoxStyle (juce::Slider::TextBoxRight, false, 56, 20);
    volume.textFromValueFunction = [] (double v) { return v <= -60.0 ? juce::String ("-inf") : (v > 0 ? "+" : "") + juce::String (v, 1); };
    volume.valueFromTextFunction = [] (const juce::String& s) { return s.trim().startsWithIgnoreCase ("-inf") ? -60.0 : s.getDoubleValue(); };
    volume.setTitle ("Soundboard volume");
    volume.setTooltip ("Soundboard volume in dB. Double-click or Home for 0 dB.");
    volume.setWantsKeyboardFocus (true);
    makeClickable (volume);
    volume.onValueChange = [this]
    {
        board.volumeDb.store ((float) volume.getValue());
        if (onChanged) onChanged();
    };
    addAndMakeVisible (volume);

    meter.setTitle ("Soundboard meter");
    addAndMakeVisible (meter);

    browseButton.setTooltip ("Browse & download sounds from Myinstants or your local cache.");
    browseButton.onClick = [this] { if (onOpenBrowser) onOpenBrowser (-1, page); };
    makeClickable (browseButton);
    addAndMakeVisible (browseButton);

    stopButton.setTooltip ("Stop every pad that's playing.");
    stopButton.onClick = [this] { board.stopAll(); };
    makeClickable (stopButton);
    addAndMakeVisible (stopButton);

    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& btn = sendButtons[(size_t) b];
        btn.setButtonText (engine.getBusName (b));
        makeLamp (btn, "accent");
        btn.setTitle ("Play the soundboard on " + engine.getBusName (b));
        btn.onClick = [this, b] { board.busOn[b].store (sendButtons[(size_t) b].getToggleState()); if (onChanged) onChanged(); };
        addChildComponent (btn);
    }

    refresh();
    startTimerHz (30);
}

SoundboardPanel::~SoundboardPanel() = default;

void SoundboardPanel::setPage (int newPage)
{
    page = juce::jlimit (0, (int) pageButtons.size() - 1, newPage);
    refresh();
}

void SoundboardPanel::refresh()
{
    for (int slot = 0; slot < Soundboard::padsPerPage; ++slot)
    {
        const int i = padAt (slot);
        const auto info = board.getPadInfo (i);
        auto& pad = *pads[(size_t) slot];
        pad.index = i;
        pad.name = info.name;
        pad.seconds = info.seconds;
        pad.mode = info.mode;
        pad.colour = info.colour;
        pad.volumeDb = info.volumeDb;
        pad.playing = board.isPlaying (i);
        const juce::String key (slot + 1);
        pad.setTitle (info.name.isEmpty() ? "Pad " + juce::String (i + 1) + ", empty. Press Enter to load a sound."
                                          : "Pad " + juce::String (i + 1) + ", " + info.name + ", " + modeNames[info.mode]);
        pad.setTooltip (info.name.isEmpty()
            ? juce::String ("Load a sound (WAV, MP3, FLAC, Ogg, up to 60 s), or drop a file here.")
            : info.mode == Soundboard::Hold ? "Hold the pad or key " + key + " to play. Right-click (or M) for volume, mode, colour and more."
            : info.mode == Soundboard::Restart ? "Click or press " + key + " to play from the start. Right-click (or M) for volume, mode, colour and more."
            : "Click or press " + key + " to play, again to stop. Right-click (or M) for volume, mode, colour and more.");
        pad.repaint();
    }

    for (int pg = 0; pg < (int) pageButtons.size(); ++pg)
        pageButtons[(size_t) pg].setToggleState (pg == page, juce::dontSendNotification);

    volume.setValue (board.volumeDb.load(), juce::dontSendNotification);
    for (int b = 0; b < kNumBuses; ++b)
    {
        sendButtons[(size_t) b].setButtonText (engine.getBusName (b));
        sendButtons[(size_t) b].setTitle ("Play the soundboard on " + engine.getBusName (b));
        sendButtons[(size_t) b].setToggleState (board.busOn[b].load(), juce::dontSendNotification);
        sendButtons[(size_t) b].setVisible (engine.getBus (b).active.load());
    }
    resized();
    repaint();
}

void SoundboardPanel::timerCallback()
{
    meter.tick();

    for (auto& p : pads)
    {
        const bool now = board.isPlaying (p->index);
        const float progress = board.getProgress (p->index);
        if (now != p->playing || (now && std::abs (progress - p->progress) > 0.002f))
        {
            p->playing = now;
            p->progress = progress;
            p->repaint();
        }
    }

    // A page key lights while any of its pads plays, so a sound on a hidden page is visible.
    for (int pg = 0; pg < (int) pageButtons.size(); ++pg)
    {
        bool any = false;
        for (int s = 0; s < Soundboard::padsPerPage && ! any; ++s)
            any = board.isPlaying (pg * Soundboard::padsPerPage + s);
        const juce::String text = juce::String (pageNames[pg]) + (any && pg != page ? juce::String::fromUTF8 ("\xe2\x80\xa2") : juce::String());
        if (pageButtons[(size_t) pg].getButtonText() != text)
            pageButtons[(size_t) pg].setButtonText (text);
    }
}

bool SoundboardPanel::pressKey (const juce::KeyPress& k)
{
    const int c = k.getKeyCode();
    if (c < '0' || c > '9' || k.getModifiers().isAnyModifierKeyDown())
        return false;

    const int slot = c == '0' ? 9 : c - '1';
    if (keyHeld[(size_t) slot] == 0)   // key repeat while held does nothing
    {
        keyHeld[(size_t) slot] = padAt (slot) + 1;
        board.trigger (padAt (slot));
    }
    return true;
}

void SoundboardPanel::releaseKeys()
{
    for (int slot = 0; slot < Soundboard::padsPerPage; ++slot)
        if (keyHeld[(size_t) slot] != 0 && ! juce::KeyPress::isKeyCurrentlyDown (Soundboard::keyForSlot (slot)))
        {
            board.release (keyHeld[(size_t) slot] - 1);
            keyHeld[(size_t) slot] = 0;
        }
}

bool SoundboardPanel::keyPressed (const juce::KeyPress& k)
{
    return pressKey (k);
}

bool SoundboardPanel::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (auto& f : files)
        if (isAudioFile (f))
            return true;
    return false;
}

void SoundboardPanel::filesDropped (const juce::StringArray& files, int x, int y)
{
    // Dropped on a pad: that pad, then the next ones for more files. Elsewhere: the page's empty pads.
    int target = -1;
    for (auto& p : pads)
        if (p->getBounds().contains (x, y))
            target = p->index;

    juce::StringArray errors;
    int next = target >= 0 ? target : padAt (0);
    for (auto& f : files)
    {
        if (! isAudioFile (f))
            continue;
        if (target < 0)
            while (next < Soundboard::numPads && board.getPadInfo (next).file.isNotEmpty())
                ++next;
        if (next >= Soundboard::numPads)
            break;
        juce::String error;
        if (! board.loadPad (next, juce::File (f), error))
            errors.add (error);
        ++next;
    }

    if (! errors.isEmpty())
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't load every sound", errors.joinIntoString ("\n"));
    refresh();
    if (onChanged) onChanged();
}

void SoundboardPanel::loadPad (int index)
{
    chooser = std::make_unique<juce::FileChooser> ("Load a sound for pad " + juce::String (index + 1),
                                                   juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                   "*.wav;*.mp3;*.flac;*.ogg;*.aif;*.aiff");
    juce::Component::SafePointer<SoundboardPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe, index] (const juce::FileChooser& fc)
        {
            if (safe == nullptr || fc.getResult() == juce::File())
                return;

            juce::String error;
            if (! safe->board.loadPad (index, fc.getResult(), error))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't load the sound", error);
            safe->refresh();
            if (safe->onChanged) safe->onChanged();
        });
}

void SoundboardPanel::renamePad (int index)
{
    auto* w = new juce::AlertWindow ("Rename pad " + juce::String (index + 1), {}, juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", board.getPadInfo (index).name, "Name");
    w->addButton ("Rename", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<SoundboardPanel> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, index] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        const auto name = w->getTextEditorContents ("name").trim();
        if (name.isNotEmpty())
            safe->board.renamePad (index, name);
        safe->refresh();
        if (safe->onChanged) safe->onChanged();
    }), true);
}

void SoundboardPanel::showPadVolume (int index)
{
    auto slider = std::make_unique<DbSlider> (juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
    slider->setRange (-60.0, 12.0, 0.1);
    slider->setSkewFactorFromMidPoint (-12.0);
    slider->setDoubleClickReturnValue (true, 0.0);
    slider->setTextBoxStyle (juce::Slider::TextBoxRight, false, 56, 20);
    slider->textFromValueFunction = [] (double v) { return v <= -60.0 ? juce::String ("-inf") : (v > 0 ? "+" : "") + juce::String (v, 1); };
    slider->valueFromTextFunction = [] (const juce::String& s) { return s.trim().startsWithIgnoreCase ("-inf") ? -60.0 : s.getDoubleValue(); };
    slider->setValue (board.getPadInfo (index).volumeDb, juce::dontSendNotification);
    slider->setTitle ("Pad " + juce::String (index + 1) + " volume");
    slider->setTooltip ("This pad's volume in dB, before the soundboard volume. Double-click or Home for 0 dB.");
    slider->setSize (260, 32);
    juce::Component::SafePointer<SoundboardPanel> safe (this);
    auto* s = slider.get();
    s->onValueChange = [safe, s, index]
    {
        if (safe == nullptr)
            return;
        safe->board.setPadVolume (index, (float) s->getValue());
        safe->refresh();
        if (safe->onChanged) safe->onChanged();
    };

    for (auto& p : pads)
        if (p->index == index)
        {
            juce::CallOutBox::launchAsynchronously (std::move (slider), p->getScreenBounds(), nullptr);
            s->grabKeyboardFocus();
            break;
        }
}

namespace
{
    class PadTrimEditor final : public juce::Component, private juce::Timer
    {
    public:
        PadTrimEditor (Soundboard& sb, int padIdx, std::function<void()> onChangeFn)
            : board (sb), index (padIdx), onEdit (std::move (onChangeFn))
        {
            const auto info = board.getPadInfo (index);
            duration = std::max (0.01, info.seconds);
            trimStart = juce::jlimit (0.0, duration * 0.99, info.trimStartSec);
            trimEnd   = (info.trimEndSec <= 0.0 || info.trimEndSec > duration) ? duration
                      : juce::jmax (trimStart + 0.01, info.trimEndSec);

            board.getWaveformPeaks (index, minPeaks, maxPeaks, 260);

            playBtn.setButtonText (board.isPlaying (index) ? "Stop" : "Audition");
            makeButtonVariant (playBtn, "primary");
            playBtn.onClick = [this] { board.trigger (index); };
            addAndMakeVisible (playBtn);

            resetBtn.setButtonText ("Reset");
            makeButtonVariant (resetBtn, "subtle");
            resetBtn.onClick = [this]
            {
                trimStart = 0.0;
                trimEnd = duration;
                board.setPadTrim (index, 0.0, 0.0);
                board.setPadFades (index, 0.0f, 0.0f);
                board.setPadPitch (index, 0.0f);
                pitchSlider.setValue (0.0, juce::dontSendNotification);
                fadeInSlider.setValue (0.0, juce::dontSendNotification);
                fadeOutSlider.setValue (0.0, juce::dontSendNotification);
                notify();
                repaint();
            };
            addAndMakeVisible (resetBtn);

            auto setupRow = [this] (DbSlider& s, double lo, double hi, double step, double val, const juce::String& suf, double defVal)
            {
                s.setRange (lo, hi, step);
                s.setTextValueSuffix (suf);
                s.setDoubleClickReturnValue (true, defVal);
                s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 68, 22);
                s.setValue (val, juce::dontSendNotification);
                addAndMakeVisible (s);
            };

            setupRow (volSlider,     -60.0,   12.0,  0.5, info.volumeDb,       " dB", 0.0);
            setupRow (pitchSlider,   -12.0,   12.0,  0.1, info.pitchSemitones, " st", 0.0);
            setupRow (fadeInSlider,    0.0, 2000.0,  5.0, info.fadeInMs,       " ms", 0.0);
            setupRow (fadeOutSlider,   0.0, 2000.0,  5.0, info.fadeOutMs,      " ms", 0.0);

            volSlider.onValueChange     = [this] { board.setPadVolume (index, (float) volSlider.getValue()); notify(); };
            pitchSlider.onValueChange   = [this] { board.setPadPitch  (index, (float) pitchSlider.getValue()); notify(); repaint(); };
            fadeInSlider.onValueChange  = [this] { board.setPadFades  (index, (float) fadeInSlider.getValue(), (float) fadeOutSlider.getValue()); notify(); repaint(); };
            fadeOutSlider.onValueChange = [this] { board.setPadFades  (index, (float) fadeInSlider.getValue(), (float) fadeOutSlider.getValue()); notify(); repaint(); };

            setSize (510, 326);
            startTimerHz (30);
        }

        ~PadTrimEditor() override { stopTimer(); }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.fillAll (t.panel);

            const auto info = board.getPadInfo (index);
            g.setFont (Theme::ui (13.0f, true));
            g.setColour (t.text);
            g.drawText ("PAD " + juce::String (index + 1) + juce::String::fromUTF8 (" \xc2\xb7 ") + info.name, headerArea, juce::Justification::centredLeft, true);

            // Waveform box
            const auto wf = waveArea.toFloat();
            g.setColour (t.well);
            g.fillRoundedRectangle (wf, Theme::controlRadius);

            const float x0 = secToX (trimStart);
            const float x1 = secToX (trimEnd);
            const float midY = wf.getCentreY();
            const float halfH = wf.getHeight() * 0.44f;

            // Active region highlight
            g.setColour (t.accent.withAlpha (0.09f));
            g.fillRect (juce::Rectangle<float> (x0, wf.getY() + 1.0f, std::max (1.0f, x1 - x0), wf.getHeight() - 2.0f));

            // Min/max waveform columns
            const int n = (int) minPeaks.size();
            for (int i = 0; i < n; ++i)
            {
                const float px = wf.getX() + ((float) i + 0.5f) / (float) n * wf.getWidth();
                const bool inTrim = px >= x0 && px <= x1;
                g.setColour (inTrim ? t.accent.withAlpha (0.85f) : t.textFaint.withAlpha (0.28f));
                const float yTop = midY - std::clamp (maxPeaks[(size_t) i], -1.0f, 1.0f) * halfH;
                const float yBot = midY - std::clamp (minPeaks[(size_t) i], -1.0f, 1.0f) * halfH;
                g.fillRect (px, std::min (yTop, yBot), 1.3f, std::max (1.5f, std::abs (yBot - yTop)));
            }

            // Fade-in & fade-out envelope lines
            const float fiSec = (float) fadeInSlider.getValue() * 0.001f;
            const float foSec = (float) fadeOutSlider.getValue() * 0.001f;
            g.setColour (t.meterLow.withAlpha (0.85f));
            if (fiSec > 0.005f)
            {
                const float fxEnd = juce::jmin (x1, secToX (trimStart + fiSec));
                g.drawLine (x0, wf.getBottom() - 2.0f, fxEnd, wf.getY() + 2.0f, 1.6f);
            }
            if (foSec > 0.005f)
            {
                const float fxStart = juce::jmax (x0, secToX (trimEnd - foSec));
                g.drawLine (fxStart, wf.getY() + 2.0f, x1, wf.getBottom() - 2.0f, 1.6f);
            }

            // Playhead while playing
            if (board.isPlaying (index))
            {
                const float prog = board.getProgress (index);
                const float playX = x0 + prog * (x1 - x0);
                g.setColour (juce::Colours::white.withAlpha (0.9f));
                g.fillRect (playX - 0.75f, wf.getY() + 1.0f, 1.5f, wf.getHeight() - 2.0f);
            }

            // Trim handles (IN / OUT)
            auto drawHandle = [&] (float hx, const char* tag, bool leftSide)
            {
                g.setColour (t.accent);
                g.fillRect (hx - 1.0f, wf.getY(), 2.0f, wf.getHeight());
                const juce::Rectangle<float> tab (leftSide ? hx : hx - 26.0f, wf.getY() + 2.0f, 26.0f, 14.0f);
                g.fillRoundedRectangle (tab, 3.0f);
                g.setFont (Theme::ui (9.5f, true));
                g.setColour (t.onAccent);
                g.drawText (tag, tab, juce::Justification::centred);
            };
            drawHandle (x0, "IN",  true);
            drawHandle (x1, "OUT", false);

            g.setColour (t.line);
            g.drawRoundedRectangle (wf.reduced (0.5f), Theme::controlRadius, 1.0f);

            // Time summary below waveform
            g.setFont (Theme::mono (11.0f));
            g.setColour (t.textDim);
            const double activeLen = std::max (0.0, trimEnd - trimStart) / std::pow (2.0, pitchSlider.getValue() / 12.0);
            g.drawText ("In " + juce::String (trimStart, 2) + "s   Out " + juce::String (trimEnd, 2)
                        + "s   Length " + juce::String (activeLen, 2) + "s (of " + juce::String (duration, 2) + "s)",
                        timeReadoutArea, juce::Justification::centredLeft);

            // Row labels
            g.setFont (Theme::ui (12.0f));
            g.setColour (t.textDim);
            const char* labels[4] { "Volume", "Pitch / Speed", "Fade In", "Fade Out" };
            for (int r = 0; r < 4; ++r)
                g.drawText (labels[r], rowLabelAreas[(size_t) r], juce::Justification::centredLeft);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (14);
            auto top = r.removeFromTop (26);
            resetBtn.setBounds (top.removeFromRight (64));
            top.removeFromRight (6);
            playBtn.setBounds (top.removeFromRight (84));
            top.removeFromRight (8);
            headerArea = top;

            r.removeFromTop (8);
            waveArea = r.removeFromTop (102);
            r.removeFromTop (4);
            timeReadoutArea = r.removeFromTop (18);
            r.removeFromTop (8);

            DbSlider* sliders[4] { &volSlider, &pitchSlider, &fadeInSlider, &fadeOutSlider };
            for (int i = 0; i < 4; ++i)
            {
                auto row = r.removeFromTop (28);
                rowLabelAreas[(size_t) i] = row.removeFromLeft (96);
                sliders[i]->setBounds (row);
                r.removeFromTop (4);
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu() && (waveArea.toFloat().expanded (6.0f, 0.0f).contains (e.position)
                                         || timeReadoutArea.toFloat().contains (e.position)))
            {
                const float d0 = std::abs (e.position.x - secToX (trimStart));
                const float d1 = std::abs (e.position.x - secToX (trimEnd));
                const bool editStart = waveArea.toFloat().expanded (6.0f, 0.0f).contains (e.position)
                                     ? (d0 <= d1)
                                     : (e.position.x < (float) timeReadoutArea.getCentreX());
                juce::Component::SafePointer<PadTrimEditor> safe (this);
                showCustomValuePopup (
                    this, localAreaToGlobal (juce::Rectangle<int> ((int) e.position.x - 10, (int) e.position.y - 10, 20, 20)),
                    editStart ? "Trim start (seconds)" : "Trim end (seconds)",
                    juce::String (editStart ? trimStart : trimEnd, 2) + " s",
                    "0.00 .. " + juce::String (duration, 2) + " s",
                    [safe, editStart] (const juce::String& txt)
                    {
                        if (safe == nullptr) return;
                        const double sec = txt.trim().getDoubleValue();
                        const double minGap = std::min (0.02, safe->duration * 0.02);
                        if (editStart)
                            safe->trimStart = juce::jlimit (0.0, safe->trimEnd - minGap, sec);
                        else
                            safe->trimEnd = juce::jlimit (safe->trimStart + minGap, safe->duration, sec);
                        safe->board.setPadTrim (safe->index, safe->trimStart,
                                                safe->trimEnd >= safe->duration - 1.0e-3 ? 0.0 : safe->trimEnd);
                        safe->notify();
                        safe->repaint();
                    },
                    [safe, editStart]
                    {
                        if (safe == nullptr) return;
                        if (editStart) safe->trimStart = 0.0;
                        else           safe->trimEnd = safe->duration;
                        safe->board.setPadTrim (safe->index, safe->trimStart,
                                                safe->trimEnd >= safe->duration - 1.0e-3 ? 0.0 : safe->trimEnd);
                        safe->notify();
                        safe->repaint();
                    });
                return;
            }

            if (! waveArea.toFloat().expanded (6.0f, 0.0f).contains (e.position))
                return;
            const float d0 = std::abs (e.position.x - secToX (trimStart));
            const float d1 = std::abs (e.position.x - secToX (trimEnd));
            dragHandle = (d0 <= d1) ? 0 : 1;
            applyWaveDrag (e.position.x);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragHandle >= 0)
                applyWaveDrag (e.position.x);
        }

        void mouseUp (const juce::MouseEvent&) override { dragHandle = -1; }

    private:
        void timerCallback() override
        {
            const bool nowPlaying = board.isPlaying (index);
            if (nowPlaying != wasPlaying)
            {
                wasPlaying = nowPlaying;
                playBtn.setButtonText (nowPlaying ? "Stop" : "Audition");
            }
            if (nowPlaying)
                repaint (waveArea);
        }

        float secToX (double sec) const noexcept
        {
            const auto wf = waveArea.toFloat();
            return wf.getX() + (float) juce::jlimit (0.0, 1.0, sec / duration) * wf.getWidth();
        }

        double xToSec (float x) const noexcept
        {
            const auto wf = waveArea.toFloat();
            if (wf.getWidth() <= 1.0f) return 0.0;
            return juce::jlimit (0.0, duration, (double) ((x - wf.getX()) / wf.getWidth()) * duration);
        }

        void applyWaveDrag (float x)
        {
            const double sec = xToSec (x);
            const double minGap = std::min (0.02, duration * 0.02);
            if (dragHandle == 0)
                trimStart = juce::jlimit (0.0, trimEnd - minGap, sec);
            else if (dragHandle == 1)
                trimEnd = juce::jlimit (trimStart + minGap, duration, sec);

            board.setPadTrim (index, trimStart, trimEnd >= duration - 1.0e-3 ? 0.0 : trimEnd);
            notify();
            repaint();
        }

        void notify() { if (onEdit) onEdit(); }

        Soundboard& board;
        int index;
        std::function<void()> onEdit;
        double duration = 1.0, trimStart = 0.0, trimEnd = 1.0;
        int dragHandle = -1;
        bool wasPlaying = false;
        std::vector<float> minPeaks, maxPeaks;

        juce::TextButton playBtn, resetBtn;
        DbSlider volSlider     { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        DbSlider pitchSlider   { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        DbSlider fadeInSlider  { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        DbSlider fadeOutSlider { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        juce::Rectangle<int> headerArea, waveArea, timeReadoutArea;
        std::array<juce::Rectangle<int>, 4> rowLabelAreas;
    };
}

void SoundboardPanel::showPadEditor (int index)
{
    for (auto& p : pads)
    {
        if (p->index == index)
        {
            auto editor = std::make_unique<PadTrimEditor> (board, index, [this]
            {
                refresh();
                if (onChanged) onChanged();
            });
            juce::CallOutBox::launchAsynchronously (std::move (editor), p->getScreenBounds(), nullptr);
            break;
        }
    }
}

void SoundboardPanel::showPadMenu (int index)
{
    const auto info = board.getPadInfo (index);
    const bool loaded = info.file.isNotEmpty();
    auto changed = [this] { refresh(); if (onChanged) onChanged(); };

    juce::PopupMenu menu, modes, colours;
    for (int m = 0; m < Soundboard::numModes; ++m)
        modes.addItem (modeNames[m], true, info.mode == m, [this, index, m, changed] { board.setPadMode (index, m); changed(); });
    colours.addItem ("By position", true, info.colour < 0, [this, index, changed] { board.setPadColour (index, -1); changed(); });
    for (int c = 0; c < 8; ++c)
        colours.addItem (padColourNames[c], true, info.colour == c, [this, index, c, changed] { board.setPadColour (index, c); changed(); });

    menu.addItem (loaded ? "Replace sound..." : "Load sound...", [this, index] { loadPad (index); });
    menu.addItem ("Browse Myinstants...", [this, index] { if (onOpenBrowser) onOpenBrowser (index, page); });
    menu.addItem ("Edit trim, fade & pitch...", loaded, false, [this, index] { showPadEditor (index); });
    menu.addItem ("Rename...", loaded, false, [this, index] { renamePad (index); });
    menu.addItem ("Volume...", loaded, false, [this, index] { showPadVolume (index); });
    menu.addSubMenu ("Mode", modes, loaded);
    menu.addSubMenu ("Colour", colours, loaded);
    menu.addSeparator();
    menu.addItem ("Clear", loaded, false, [this, index, changed] { board.clearPad (index); changed(); });

    juce::Component* target = this;
    for (auto& p : pads)
        if (p->index == index)
            target = p.get();
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target));
}

void SoundboardPanel::paint (juce::Graphics& g)
{
    if (getWidth() >= getHeight())
        Theme::drawFaceplate (g, getLocalBounds().toFloat());   // the bar; in the sidebar it sits on the sidebar itself
    Theme::drawLegend (g, "Page " + juce::String (pageNames[page]) + " (keys 1-0)", padsLegend);
    Theme::drawLegend (g, "Volume", volumeLegend);
    Theme::drawLegend (g, "Play on", sendsLegend);
}

namespace
{
    constexpr int sbRowH = 28, sbPadH = 52, sbKeyW = 60, sbLegendH = 16;
    // Play on: one bus per row (a list) up to 4, two per row past that.
    int sendsPerRow (int visibleSends) { return visibleSends > 4 ? 2 : 1; }
    int sendRows (int visibleSends, int)
    {
        const int perRow = sendsPerRow (visibleSends);
        return juce::jmax (1, (visibleSends + perRow - 1) / perRow);
    }
}

int SoundboardPanel::preferredHeight (int width) const
{
    int visibleSends = 0;
    for (auto& b : sendButtons)
        visibleSends += b.isVisible() ? 1 : 0;
    const int inner = width;
    const int padRows = Soundboard::padsPerPage / 2;
    return 24 + Theme::s2                                                        // page keys (the sidebar titles it)
         + sbLegendH + Theme::s1 + padRows * sbPadH + (padRows - 1) * (Theme::s1 + 2) + Theme::s3   // pads
         + sbRowH + Theme::s2                                                    // volume
         + sbLegendH + Theme::s1 + sendRows (visibleSends, inner) * (24 + Theme::s1) + Theme::s2  // play on
         + sbRowH;                                                               // Browse, Stop all
}

void SoundboardPanel::resized()
{
    auto r = getLocalBounds().reduced (getHeight() > getWidth() ? 0 : Theme::s3);
    constexpr int rowH = 28;

    if (getHeight() > getWidth())
    {
        // Sidebar column: everything top to bottom. The sidebar's title names it, so no plate.
        tape.setBounds ({});
        {
            auto pagesRow = r.removeFromTop (24);
            const int n = (int) pageButtons.size();
            const int w = (pagesRow.getWidth() - (n - 1) * Theme::s1) / n;
            for (int pg = 0; pg < n; ++pg)
            {
                pageButtons[(size_t) pg].setBounds (pagesRow.removeFromLeft (w));
                pagesRow.removeFromLeft (Theme::s1);
            }
        }
        r.removeFromTop (Theme::s2);

        padsLegend = r.removeFromTop (sbLegendH);
        r.removeFromTop (Theme::s1);
        const int padRows = Soundboard::padsPerPage / 2, gap = Theme::s1 + 2;
        auto grid = r.removeFromTop (padRows * sbPadH + (padRows - 1) * gap);
        meter.setBounds (grid.removeFromRight (16));
        grid.removeFromRight (Theme::s2);
        const int pw = (grid.getWidth() - gap) / 2;
        for (int i = 0; i < (int) pads.size(); ++i)
            pads[(size_t) i]->setBounds (grid.getX() + (i % 2) * (pw + gap), grid.getY() + (i / 2) * (sbPadH + gap), pw, sbPadH);
        r.removeFromTop (Theme::s3);

        auto volumeRow = r.removeFromTop (rowH);
        volumeLegend = volumeRow.removeFromLeft (56);
        volume.setBounds (volumeRow);
        r.removeFromTop (Theme::s2);

        sendsLegend = r.removeFromTop (sbLegendH);
        r.removeFromTop (Theme::s1);
        int visibleSends = 0;
        for (auto& b : sendButtons)
            visibleSends += b.isVisible() ? 1 : 0;
        const int perRow = sendsPerRow (visibleSends);
        const int keyW = (r.getWidth() - (perRow - 1) * Theme::s1) / perRow;
        auto sendsArea = r.removeFromTop (sendRows (visibleSends, r.getWidth()) * (24 + Theme::s1));
        int col = 0;
        auto row = sendsArea.removeFromTop (24);
        for (int i : engine.getBusDisplayOrder())
        {
            auto& b = sendButtons[(size_t) i];
            if (! b.isVisible())
                continue;
            if (col == perRow)
            {
                sendsArea.removeFromTop (Theme::s1);
                row = sendsArea.removeFromTop (24);
                col = 0;
            }
            b.setBounds (row.removeFromLeft (keyW));
            row.removeFromLeft (Theme::s1);
            ++col;
        }
        r.removeFromTop (Theme::s2);

        auto buttons = r.removeFromTop (rowH);
        const int halfW = (buttons.getWidth() - Theme::s1) / 2;
        browseButton.setBounds (buttons.removeFromLeft (halfW));
        buttons.removeFromLeft (Theme::s1);
        stopButton.setBounds (buttons);
        return;
    }

    // Left: name, page keys, Browse and Stop all.
    auto left = r.removeFromLeft (156);
    tape.setBounds (left.removeFromTop (rowH));
    auto bottomLeft = left.removeFromBottom (rowH);
    const int halfW = (bottomLeft.getWidth() - Theme::s1) / 2;
    browseButton.setBounds (bottomLeft.removeFromLeft (halfW));
    bottomLeft.removeFromLeft (Theme::s1);
    stopButton.setBounds (bottomLeft);
    {
        auto pagesRow = left.withSizeKeepingCentre (left.getWidth(), juce::jmin (left.getHeight() - 2 * Theme::s1, 24));
        const int n = (int) pageButtons.size();
        const int w = (pagesRow.getWidth() - (n - 1) * Theme::s1) / n;
        for (int pg = 0; pg < n; ++pg)
        {
            pageButtons[(size_t) pg].setBounds (pagesRow.removeFromLeft (w));
            pagesRow.removeFromLeft (Theme::s1);
        }
    }
    r.removeFromLeft (Theme::s4);

    // Right: volume on top, the buses it plays on below.
    int visibleSends = 0;
    for (auto& b : sendButtons)
        visibleSends += b.isVisible() ? 1 : 0;
    const int keyW = 44;
    const int rightW = 56 + juce::jmax (180, visibleSends * (keyW + Theme::s1));
    auto right = r.removeFromRight (rightW);
    r.removeFromRight (Theme::s3);

    auto volumeRow = right.removeFromTop (rowH);
    volumeLegend = volumeRow.removeFromLeft (56);
    volume.setBounds (volumeRow);
    auto sendsRow = right.removeFromBottom (rowH);
    sendsLegend = sendsRow.removeFromLeft (56);
    for (int i : engine.getBusDisplayOrder())
    {
        auto& b = sendButtons[(size_t) i];
        if (! b.isVisible())
            continue;
        b.setBounds (sendsRow.removeFromLeft (keyW));
        sendsRow.removeFromLeft (Theme::s1);
    }

    // Meter between the pads and the controls, full height.
    meter.setBounds (r.removeFromRight (16));
    r.removeFromRight (Theme::s3);

    // Pads: the page's 8 in a row across the middle.
    padsLegend = r.removeFromTop (16);
    r.removeFromTop (Theme::s1);
    const int n = (int) pads.size(), gap = Theme::s1 + 2;
    const int pw = (r.getWidth() - (n - 1) * gap) / n;
    for (int i = 0; i < n; ++i)
        pads[(size_t) i]->setBounds (r.getX() + i * (pw + gap), r.getY(), pw, r.getHeight());
}
