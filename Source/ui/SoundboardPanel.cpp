#include "ui/SoundboardPanel.h"
#include "ui/Theme.h"
#include "ui/OpenMixLookAndFeel.h"

// Pad colour names (the palette lives in Soundboard::padAccentArgb so desktop & Remote match).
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
    double seconds = 0.0, rawSeconds = 0.0;
    int mode = Soundboard::OneShot, colour = -1, regionCount = 0;
    float volumeDb = 0.0f, pitchSemitones = 0.0f, speed = 1.0f, fadeInMs = 0.0f, fadeOutMs = 0.0f, progress = 0.0f;
    bool playing = false, trimmed = false, reversed = false, customBuses = false, ducking = false;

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
        const auto padColour = juce::Colour (Soundboard::padAccentArgb (index, colour));

        if (empty)
        {
            // Empty slot: a dashed outline only, so loaded pads are what the eye finds first.
            if (down || highlighted)
            {
                g.setColour (t.text.withAlpha (down ? 0.10f : 0.05f));
                g.fillRoundedRectangle (r, Theme::controlRadius);
            }
            juce::Path outline, dashed;
            outline.addRoundedRectangle (r.reduced (0.5f), Theme::controlRadius);
            const float dashes[] { 4.0f, 3.0f };
            juce::PathStrokeType (1.0f).createDashedStroke (dashed, outline, dashes, 2);
            g.setColour (highlighted ? t.controlEdge : t.line.interpolatedWith (t.controlEdge, 0.35f));
            g.fillPath (dashed);

            auto inner = getLocalBounds().reduced (8, 6);
            g.setColour (t.textFaint);
            g.setFont (Theme::mono (10.5f));
            g.drawText (juce::String (key), inner.removeFromTop (14), juce::Justification::centredRight);
            g.setColour (highlighted ? t.text : t.textFaint);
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
            if (std::abs (pitchSemitones) >= 0.05f) detail << juce::String::fromUTF8 (" \xc2\xb7 ") << (pitchSemitones > 0 ? "+" : "") << juce::String (pitchSemitones, 1) << " st";
            if (std::abs (speed - 1.0f) >= 0.01f) detail << juce::String::fromUTF8 (" \xc2\xb7 ") << juce::String (speed, 2) << "x";
            if (regionCount > 0) detail << juce::String::fromUTF8 (" \xc2\xb7 ") << regionCount << (regionCount == 1 ? " sec" : " secs");
            if (reversed) detail << juce::String::fromUTF8 (" \xc2\xb7 Rev");
            if (customBuses) detail << juce::String::fromUTF8 (" \xc2\xb7 Route");
            if (ducking) detail << juce::String::fromUTF8 (" \xc2\xb7 Duck");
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
            if (p->name.isEmpty())
                loadPad (p->index);
            else
            {
                const bool willRestart = (p->mode == Soundboard::Restart || ! p->playing);
                board.trigger (p->index);
                if (willRestart)
                {
                    p->playing = true;
                    p->progress = 0.0f;
                    p->repaint();
                }
            }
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
        pad.rawSeconds = info.seconds;
        pad.seconds = Soundboard::effectiveSeconds (info);
        pad.trimmed = Soundboard::isTrimmed (info);
        pad.mode = info.mode;
        pad.colour = info.colour;
        pad.volumeDb = info.volumeDb;
        pad.pitchSemitones = info.pitchSemitones;
        pad.speed = info.speed;
        pad.fadeInMs = info.fadeInMs;
        pad.fadeOutMs = info.fadeOutMs;
        pad.reversed = info.reversed;
        pad.customBuses = info.customBuses;
        pad.ducking = info.duckTarget != -1;
        pad.regionCount = (int) info.regions.size();
        pad.playing = board.isPlaying (i);
        const juce::String key ((slot + 1) % 10);
        pad.setTitle (info.name.isEmpty() ? "Pad " + juce::String (i + 1) + ", empty. Press Enter to load a sound."
                                          : "Pad " + juce::String (i + 1) + ", " + info.name + ", " + modeNames[info.mode]);
        if (info.name.isEmpty())
        {
            pad.setTooltip ("Load a sound (WAV, MP3, FLAC, Ogg, up to 60 s), or drop a file here.");
        }
        else
        {
            const juce::String dot = juce::String::fromUTF8 (" \xc2\xb7 ");
            juce::String tip = info.name + " (" + juce::String (pad.seconds, 1) + " s";
            if (pad.trimmed)
                tip << ", trimmed from " << juce::String (info.seconds, 1) << " s";
            tip << ")" << dot << modeNames[info.mode];
            if (std::abs (info.volumeDb) >= 0.05f)
                tip << dot << (info.volumeDb > 0.0f ? "+" : "") << juce::String (info.volumeDb, 1) << " dB";
            if (std::abs (info.pitchSemitones) >= 0.05f)
                tip << dot << "Pitch " << (info.pitchSemitones > 0.0f ? "+" : "") << juce::String (info.pitchSemitones, 1) << " st";
            if (std::abs (info.speed - 1.0f) >= 0.01f)
                tip << dot << "Speed " << juce::String (info.speed, 2) << "x";
            if (info.fadeInMs >= 1.0f)
                tip << dot << "Fade in " << juce::roundToInt (info.fadeInMs) << " ms";
            if (info.fadeOutMs >= 1.0f)
                tip << dot << "Fade out " << juce::roundToInt (info.fadeOutMs) << " ms";
            if (info.reversed)
                tip << dot << "Reversed";
            if (info.customBuses)
            {
                juce::StringArray busNames;
                for (int b : engine.getBusDisplayOrder())
                    if (engine.getBus (b).active.load() && (info.busMask & (1u << b)) != 0)
                        busNames.add (engine.getBusName (b));
                tip << dot << "Play on: " << (busNames.isEmpty() ? juce::String ("None") : busNames.joinIntoString (", "));
            }
            if (info.duckTarget != -1)
            {
                const juce::String tgtName = info.duckTarget == -2 ? juce::String ("All other strips")
                                                                   : engine.getStripName (info.duckTarget);
                tip << dot << "Ducks " << tgtName << " (" << juce::String ((int) std::round (info.duckDb)) << " dB)";
            }
            if (! info.regions.empty())
                tip << dot << juce::String ((int) info.regions.size()) << (info.regions.size() == 1 ? " speed/pitch section" : " speed/pitch sections");
            tip << "\n";
            tip << (info.mode == Soundboard::Hold ? "Hold the pad or key " + key + " to play."
                    : info.mode == Soundboard::Restart ? "Click or press " + key + " to play from the start."
                    : "Click or press " + key + " to play, again to stop.");
            tip << " Right-click (or M) for sound editor, volume, mode and colour.";
            pad.setTooltip (tip);
        }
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

bool SoundboardPanel::isInterestedInDragSource (const SourceDetails& d)
{
    return d.description.toString().startsWith ("omx_track:");
}

void SoundboardPanel::itemDragMove (const SourceDetails& d)
{
    int hovered = -1;
    for (auto& p : pads)
        if (p->getBounds().contains (d.localPosition)) { hovered = p->index; break; }
    if (hovered != dragHoverPad)
    {
        dragHoverPad = hovered;
        repaint();
    }
}

void SoundboardPanel::itemDragExit (const SourceDetails&)
{
    if (dragHoverPad != -1)
    {
        dragHoverPad = -1;
        repaint();
    }
}

void SoundboardPanel::itemDropped (const SourceDetails& d)
{
    int target = dragHoverPad;
    for (auto& p : pads)
        if (p->getBounds().contains (d.localPosition)) { target = p->index; break; }
    dragHoverPad = -1;
    repaint();

    const auto s = d.description.toString();
    if (s.startsWith ("omx_track:") && juce::isPositiveAndBelow (target, Soundboard::numPads))
    {
        const auto trackId = s.fromFirstOccurrenceOf ("omx_track:", false, false)
                              .fromFirstOccurrenceOf (":", false, false);
        if (trackId.isNotEmpty() && onDropMediaTrack)
            onDropMediaTrack (trackId, target);
    }
}

void SoundboardPanel::paintOverChildren (juce::Graphics& g)
{
    if (! juce::isPositiveAndBelow (dragHoverPad, Soundboard::numPads))
        return;
    for (auto& p : pads)
    {
        if (p->index == dragHoverPad)
        {
            g.setColour (Theme::p().accent);
            g.drawRoundedRectangle (p->getBounds().toFloat().reduced (1.0f), 6.0f, 2.0f);
            break;
        }
    }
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
        PadTrimEditor (MixerEngine& eng, int padIdx, std::function<void()> onChangeFn)
            : engine (eng), board (eng.getSoundboard()), index (padIdx), onEdit (std::move (onChangeFn))
        {
            const auto info = board.getPadInfo (index);
            duration = std::max (0.01, info.seconds);
            trimStart = juce::jlimit (0.0, duration * 0.99, info.trimStartSec);
            trimEnd   = (info.trimEndSec <= 0.0 || info.trimEndSec > duration) ? duration
                      : juce::jmax (trimStart + 0.01, info.trimEndSec);
            regions   = info.regions;
            selectedRegion = regions.empty() ? -1 : 0;

            board.getWaveformPeaks (index, minPeaks, maxPeaks, 260);

            playBtn.setButtonText (board.isPlaying (index) ? "Stop" : "Audition");
            makeButtonVariant (playBtn, "primary");
            playBtn.onClick = [this] { board.trigger (index); };
            addAndMakeVisible (playBtn);

            normBtn.setButtonText ("Normalize");
            normBtn.setTooltip ("Set pad volume so the trimmed peak hits -0.5 dBFS.");
            makeButtonVariant (normBtn, "subtle");
            normBtn.onClick = [this]
            {
                const float db = board.normalizePad (index);
                volSlider.setValue (db, juce::dontSendNotification);
                notify();
                repaint();
            };
            addAndMakeVisible (normBtn);

            resetBtn.setButtonText ("Reset");
            makeButtonVariant (resetBtn, "subtle");
            resetBtn.onClick = [this]
            {
                trimStart = 0.0;
                trimEnd = duration;
                board.setPadTrim (index, 0.0, 0.0);
                board.setPadFades (index, 0.0f, 0.0f);
                board.setPadPitch (index, 0.0f);
                board.setPadSpeed (index, 1.0f);
                board.setPadReversed (index, false);
                board.setPadVolume (index, 0.0f);
                board.setPadBuses (index, false, 0u);
                board.setPadDuck (index, -1, -12.0f);
                regions.clear();
                selectedRegion = -1;
                board.setPadRegions (index, regions);
                volSlider.setValue (0.0, juce::dontSendNotification);
                pitchSlider.setValue (0.0, juce::dontSendNotification);
                speedSlider.setValue (1.0, juce::dontSendNotification);
                fadeInSlider.setValue (0.0, juce::dontSendNotification);
                fadeOutSlider.setValue (0.0, juce::dontSendNotification);
                reverseBtn.setToggleState (false, juce::dontSendNotification);
                syncRouteAndDuckUi();
                syncSectionUi();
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
            setupRow (speedSlider,     0.25,   2.0, 0.05, info.speed,          " x",  1.0);
            setupRow (fadeInSlider,    0.0, 2000.0,  5.0, info.fadeInMs,       " ms", 0.0);
            setupRow (fadeOutSlider,   0.0, 2000.0,  5.0, info.fadeOutMs,      " ms", 0.0);

            volSlider.onValueChange     = [this] { board.setPadVolume (index, (float) volSlider.getValue()); notify(); };
            pitchSlider.onValueChange   = [this] { board.setPadPitch  (index, (float) pitchSlider.getValue()); notify(); repaint(); };
            speedSlider.onValueChange   = [this] { board.setPadSpeed  (index, (float) speedSlider.getValue()); notify(); repaint(); };
            fadeInSlider.onValueChange  = [this] { board.setPadFades  (index, (float) fadeInSlider.getValue(), (float) fadeOutSlider.getValue()); notify(); repaint(); };
            fadeOutSlider.onValueChange = [this] { board.setPadFades  (index, (float) fadeInSlider.getValue(), (float) fadeOutSlider.getValue()); notify(); repaint(); };

            for (int m = 0; m < Soundboard::numModes; ++m)
            {
                auto& b = modeBtns[(size_t) m];
                b.setButtonText (m == 0 ? "Once" : modeShort[m]);
                makeLamp (b, "key");
                b.setToggleState (info.mode == m, juce::dontSendNotification);
                b.onClick = [this, m]
                {
                    board.setPadMode (index, m);
                    for (int k = 0; k < Soundboard::numModes; ++k)
                        modeBtns[(size_t) k].setToggleState (k == m, juce::dontSendNotification);
                    notify();
                };
                addAndMakeVisible (b);
            }

            reverseBtn.setButtonText ("Reverse");
            reverseBtn.setTooltip ("Play the trimmed region backwards.");
            makeLamp (reverseBtn, "accent");
            reverseBtn.setToggleState (info.reversed, juce::dontSendNotification);
            reverseBtn.onClick = [this]
            {
                board.setPadReversed (index, reverseBtn.getToggleState());
                notify();
                repaint();
            };
            addAndMakeVisible (reverseBtn);

            sectionBox.setTitle ("Speed / pitch sections");
            sectionBox.setTooltip ("Choose a section to edit its speed, pitch, or drag its edges on the waveform.");
            sectionBox.onChange = [this]
            {
                const int sel = sectionBox.getSelectedId() - 1;
                selectedRegion = juce::isPositiveAndBelow (sel, (int) regions.size()) ? sel : -1;
                syncSectionUi();
                repaint();
            };
            addAndMakeVisible (sectionBox);

            addSecBtn.setButtonText ("+ Section");
            addSecBtn.setTooltip ("Add a new speed/pitch section on the waveform.");
            makeButtonVariant (addSecBtn, "primary");
            addSecBtn.onClick = [this]
            {
                if ((int) regions.size() >= Soundboard::maxRegions)
                    return;
                const double span = std::max (0.05, trimEnd - trimStart);
                Soundboard::PadInfo::Region reg;
                if (regions.empty())
                {
                    reg.startSec = trimStart + span * 0.20;
                    reg.endSec   = trimStart + span * 0.50;
                    reg.speed    = 1.50f;
                }
                else
                {
                    const auto& last = regions.back();
                    reg.startSec = juce::jlimit (trimStart, trimEnd - span * 0.15, last.endSec);
                    reg.endSec   = juce::jlimit (reg.startSec + span * 0.12, trimEnd, reg.startSec + span * 0.30);
                    reg.speed    = (last.speed >= 1.05f) ? 0.65f : 1.50f;
                }
                regions.push_back (reg);
                selectedRegion = (int) regions.size() - 1;
                board.setPadRegions (index, regions);
                syncSectionUi();
                notify();
                repaint();
            };
            addAndMakeVisible (addSecBtn);

            delSecBtn.setButtonText ("Delete");
            delSecBtn.setTooltip ("Remove the selected speed/pitch section.");
            makeButtonVariant (delSecBtn, "subtle");
            delSecBtn.onClick = [this]
            {
                if (! juce::isPositiveAndBelow (selectedRegion, (int) regions.size()))
                    return;
                regions.erase (regions.begin() + selectedRegion);
                selectedRegion = regions.empty() ? -1 : juce::jmin (selectedRegion, (int) regions.size() - 1);
                board.setPadRegions (index, regions);
                syncSectionUi();
                notify();
                repaint();
            };
            addAndMakeVisible (delSecBtn);

            setupRow (secSpeedSlider, 0.25, 2.50, 0.05, 1.0, " x",  1.0);
            setupRow (secPitchSlider, -12.0, 12.0, 0.1, 0.0, " st", 0.0);
            secSpeedSlider.onValueChange = [this]
            {
                if (! juce::isPositiveAndBelow (selectedRegion, (int) regions.size()))
                    return;
                regions[(size_t) selectedRegion].speed = (float) secSpeedSlider.getValue();
                board.setPadRegions (index, regions);
                refreshSectionListLabel();
                notify();
                repaint();
            };
            secPitchSlider.onValueChange = [this]
            {
                if (! juce::isPositiveAndBelow (selectedRegion, (int) regions.size()))
                    return;
                regions[(size_t) selectedRegion].pitchSemitones = (float) secPitchSlider.getValue();
                board.setPadRegions (index, regions);
                refreshSectionListLabel();
                notify();
                repaint();
            };

            // Per-pad bus routing ("Route") & strip ducking ("Duck")
            routeDefaultBtn.setButtonText ("Default");
            routeDefaultBtn.setTooltip ("Use the Soundboard's global Play On bus buttons.");
            makeLamp (routeDefaultBtn, "key");
            routeDefaultBtn.onClick = [this]
            {
                const auto cur = board.getPadInfo (index);
                board.setPadBuses (index, false, cur.busMask);
                syncRouteAndDuckUi();
                notify();
            };
            addAndMakeVisible (routeDefaultBtn);

            for (int b : engine.getBusDisplayOrder())
            {
                if (! engine.getBus (b).active.load())
                    continue;
                activeBusOrder.push_back (b);
                auto btn = std::make_unique<StripKey> (engine.getBusName (b));
                makeLamp (*btn, "key");
                btn->onClick = [this, b]
                {
                    const auto cur = board.getPadInfo (index);
                    uint32_t mask = cur.customBuses ? cur.busMask : 0u;
                    if (! cur.customBuses)
                    {
                        for (int bb = 0; bb < kNumBuses; ++bb)
                            if (board.busOn[bb].load())
                                mask |= (1u << bb);
                    }
                    mask ^= (1u << b);
                    board.setPadBuses (index, true, mask);
                    syncRouteAndDuckUi();
                    notify();
                };
                addAndMakeVisible (*btn);
                routeBusBtns.push_back (std::move (btn));
            }

            duckTargetBox.addItem ("Off", 1);
            duckTargetBox.addItem ("All other strips", 2);
            for (int s : engine.getStripDisplayOrder())
                if (engine.getStrip (s).active.load())
                    duckTargetBox.addItem (engine.getStripName (s), 10 + s);
            duckTargetBox.onChange = [this]
            {
                const int id = duckTargetBox.getSelectedId();
                const int tgt = (id == 2) ? -2 : (id >= 10 ? id - 10 : -1);
                const float db = duckDbBox.getSelectedId() > 0 ? -(float) duckDbBox.getSelectedId() : -12.0f;
                board.setPadDuck (index, tgt, db);
                duckDbBox.setEnabled (tgt != -1);
                notify();
            };
            addAndMakeVisible (duckTargetBox);

            for (const int db : { 6, 9, 12, 18, 24 })
                duckDbBox.addItem ("-" + juce::String (db) + " dB", db);
            duckDbBox.onChange = [this]
            {
                const int id = duckTargetBox.getSelectedId();
                const int tgt = (id == 2) ? -2 : (id >= 10 ? id - 10 : -1);
                if (tgt == -1)
                    return;
                board.setPadDuck (index, tgt, -(float) duckDbBox.getSelectedId());
                notify();
            };
            addAndMakeVisible (duckDbBox);

            syncRouteAndDuckUi();
            syncSectionUi();
            setSize (530, 566);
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

            // Per-section speed/pitch bands
            for (int rIdx = 0; rIdx < (int) regions.size(); ++rIdx)
            {
                const auto& reg = regions[(size_t) rIdx];
                const float rx0 = secToX (reg.startSec);
                const float rx1 = secToX (reg.endSec);
                const bool sel = (rIdx == selectedRegion);
                const juce::Colour bandCol = reg.speed > 1.02f ? juce::Colour (0xfff0a23b)
                                           : reg.speed < 0.98f ? juce::Colour (0xff4aa8f0)
                                                               : juce::Colour (0xffa87df4);
                const juce::Rectangle<float> band (rx0, wf.getY() + 1.0f, std::max (4.0f, rx1 - rx0), wf.getHeight() - 2.0f);
                g.setColour (bandCol.withAlpha (sel ? 0.24f : 0.13f));
                g.fillRect (band);
                g.setColour (bandCol.withAlpha (sel ? 0.95f : 0.45f));
                g.drawRect (band, sel ? 1.5f : 1.0f);

                juce::String tag = "#" + juce::String (rIdx + 1) + " " + juce::String (reg.speed, 2) + "x";
                if (std::abs (reg.pitchSemitones) >= 0.05f)
                    tag << (reg.pitchSemitones > 0.0f ? " +" : " ") << juce::String (reg.pitchSemitones, 1) << "st";
                g.setFont (Theme::ui (9.5f, true));
                g.setColour (bandCol.brighter (0.35f));
                g.drawText (tag, band.reduced (4, 3).removeFromBottom (14), juce::Justification::centred, true);

                if (sel)
                {
                    // Visible drag grips on section left/right edges
                    g.setColour (bandCol.brighter (0.45f));
                    g.fillRoundedRectangle (rx0 - 2.0f, wf.getCentreY() - 9.0f, 4.0f, 18.0f, 2.0f);
                    g.fillRoundedRectangle (rx1 - 2.0f, wf.getCentreY() - 9.0f, 4.0f, 18.0f, 2.0f);
                }
            }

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

            // Fade-in & fade-out envelope lines (oriented along playback direction)
            const float spd = (float) juce::jlimit (0.25, 2.0, speedSlider.getValue());
            const float fiSec = (float) fadeInSlider.getValue() * 0.001f * spd;
            const float foSec = (float) fadeOutSlider.getValue() * 0.001f * spd;
            const bool rev = reverseBtn.getToggleState();
            g.setColour (t.meterLow.withAlpha (0.85f));
            if (fiSec > 0.005f)
            {
                if (! rev)
                    g.drawLine (x0, wf.getBottom() - 2.0f, juce::jmin (x1, secToX (trimStart + fiSec)), wf.getY() + 2.0f, 1.6f);
                else
                    g.drawLine (x1, wf.getBottom() - 2.0f, juce::jmax (x0, secToX (trimEnd - fiSec)), wf.getY() + 2.0f, 1.6f);
            }
            if (foSec > 0.005f)
            {
                if (! rev)
                    g.drawLine (juce::jmax (x0, secToX (trimEnd - foSec)), wf.getY() + 2.0f, x1, wf.getBottom() - 2.0f, 1.6f);
                else
                    g.drawLine (juce::jmin (x1, secToX (trimStart + foSec)), wf.getY() + 2.0f, x0, wf.getBottom() - 2.0f, 1.6f);
            }

            // Playhead while playing
            if (board.isPlaying (index))
            {
                const float prog = board.getProgress (index);
                const float playX = rev ? (x1 - prog * (x1 - x0)) : (x0 + prog * (x1 - x0));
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
            auto curInfo = info;
            curInfo.trimStartSec = trimStart;
            curInfo.trimEndSec = trimEnd >= duration - 1.0e-3 ? 0.0 : trimEnd;
            curInfo.speed = (float) speedSlider.getValue();
            curInfo.regions = regions;
            const double activeLen = Soundboard::effectiveSeconds (curInfo);
            g.drawText ("In " + juce::String (trimStart, 2) + "s   Out " + juce::String (trimEnd, 2)
                        + "s   Length " + juce::String (activeLen, 2) + "s (of " + juce::String (duration, 2) + "s)"
                        + (rev ? "   [REV]" : ""),
                        timeReadoutArea, juce::Justification::centredLeft);

            // Row labels
            g.setFont (Theme::ui (12.0f));
            g.setColour (t.textDim);
            const char* labels[11] { "Volume", "Pitch", "Speed", "Fade In", "Fade Out", "Mode", "Sections", "Sec Speed", "Sec Pitch", "Play on", "Duck" };
            for (int r = 0; r < 11; ++r)
                g.drawText (labels[r], rowLabelAreas[(size_t) r], juce::Justification::centredLeft);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (14);
            auto top = r.removeFromTop (26);
            resetBtn.setBounds (top.removeFromRight (60));
            top.removeFromRight (6);
            normBtn.setBounds (top.removeFromRight (78));
            top.removeFromRight (6);
            playBtn.setBounds (top.removeFromRight (80));
            top.removeFromRight (8);
            headerArea = top;

            r.removeFromTop (8);
            waveArea = r.removeFromTop (102);
            r.removeFromTop (4);
            timeReadoutArea = r.removeFromTop (18);
            r.removeFromTop (8);

            DbSlider* sliders[5] { &volSlider, &pitchSlider, &speedSlider, &fadeInSlider, &fadeOutSlider };
            for (int i = 0; i < 5; ++i)
            {
                auto row = r.removeFromTop (28);
                rowLabelAreas[(size_t) i] = row.removeFromLeft (84);
                sliders[i]->setBounds (row);
                r.removeFromTop (4);
            }
            auto modeRow = r.removeFromTop (28);
            rowLabelAreas[5] = modeRow.removeFromLeft (84);
            reverseBtn.setBounds (modeRow.removeFromRight (78));
            modeRow.removeFromRight (8);
            const int mw = (modeRow.getWidth() - 12) / Soundboard::numModes;
            for (int m = 0; m < Soundboard::numModes; ++m)
            {
                modeBtns[(size_t) m].setBounds (m == Soundboard::numModes - 1 ? modeRow : modeRow.removeFromLeft (mw));
                if (m < Soundboard::numModes - 1)
                    modeRow.removeFromLeft (4);
            }

            r.removeFromTop (8);
            auto secRow = r.removeFromTop (28);
            rowLabelAreas[6] = secRow.removeFromLeft (84);
            delSecBtn.setBounds (secRow.removeFromRight (64));
            secRow.removeFromRight (6);
            addSecBtn.setBounds (secRow.removeFromRight (84));
            secRow.removeFromRight (6);
            sectionBox.setBounds (secRow);

            r.removeFromTop (4);
            auto ssRow = r.removeFromTop (28);
            rowLabelAreas[7] = ssRow.removeFromLeft (84);
            secSpeedSlider.setBounds (ssRow);

            r.removeFromTop (4);
            auto spRow = r.removeFromTop (28);
            rowLabelAreas[8] = spRow.removeFromLeft (84);
            secPitchSlider.setBounds (spRow);

            r.removeFromTop (6);
            auto rtRow = r.removeFromTop (26);
            rowLabelAreas[9] = rtRow.removeFromLeft (84);
            routeDefaultBtn.setBounds (rtRow.removeFromLeft (64));
            if (! routeBusBtns.empty())
            {
                rtRow.removeFromLeft (4);
                const int bw = juce::jmax (36, (rtRow.getWidth() - 4 * ((int) routeBusBtns.size() - 1)) / (int) routeBusBtns.size());
                for (size_t i = 0; i < routeBusBtns.size(); ++i)
                {
                    routeBusBtns[i]->setBounds (i + 1 == routeBusBtns.size() ? rtRow : rtRow.removeFromLeft (bw));
                    if (i + 1 < routeBusBtns.size())
                        rtRow.removeFromLeft (4);
                }
            }

            r.removeFromTop (4);
            auto dkRow = r.removeFromTop (26);
            rowLabelAreas[10] = dkRow.removeFromLeft (84);
            duckDbBox.setBounds (dkRow.removeFromRight (88));
            dkRow.removeFromRight (6);
            duckTargetBox.setBounds (dkRow);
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

            // 1. Prioritize direct clicks on top IN/OUT handle tabs so trim handles are always reachable.
            const float tx0 = secToX (trimStart), tx1 = secToX (trimEnd);
            const auto wf = waveArea.toFloat();
            const juce::Rectangle<float> inTab (tx0, wf.getY(), 28.0f, 18.0f);
            const juce::Rectangle<float> outTab (tx1 - 28.0f, wf.getY(), 28.0f, 18.0f);
            if (inTab.contains (e.position))
            {
                dragHandle = 0;
                applyWaveDrag (e.position.x);
                return;
            }
            if (outTab.contains (e.position))
            {
                dragHandle = 1;
                applyWaveDrag (e.position.x);
                return;
            }

            // 2. Check sections (edges resize [2/3], body moves the whole section sideways [4]).
            auto tryPickSection = [&] (int rIdx) -> bool
            {
                const auto& reg = regions[(size_t) rIdx];
                const float rx0 = secToX (reg.startSec);
                const float rx1 = secToX (reg.endSec);
                const double clickSec = xToSec (e.position.x);
                if (std::abs (e.position.x - rx0) <= 8.0f)
                {
                    selectedRegion = rIdx;
                    dragHandle = 2;
                    syncSectionUi();
                    applyWaveDrag (e.position.x);
                    return true;
                }
                if (std::abs (e.position.x - rx1) <= 8.0f)
                {
                    selectedRegion = rIdx;
                    dragHandle = 3;
                    syncSectionUi();
                    applyWaveDrag (e.position.x);
                    return true;
                }
                if (clickSec >= reg.startSec && clickSec <= reg.endSec)
                {
                    selectedRegion = rIdx;
                    dragHandle = 4;
                    dragAnchorSec = clickSec;
                    dragOrigStart = reg.startSec;
                    dragOrigEnd   = reg.endSec;
                    syncSectionUi();
                    repaint();
                    return true;
                }
                return false;
            };

            if (juce::isPositiveAndBelow (selectedRegion, (int) regions.size()) && tryPickSection (selectedRegion))
                return;

            for (int rIdx = (int) regions.size() - 1; rIdx >= 0; --rIdx)
                if (rIdx != selectedRegion && tryPickSection (rIdx))
                    return;

            // 3. Fallback: nearest IN/OUT trim line.
            const float d0 = std::abs (e.position.x - tx0);
            const float d1 = std::abs (e.position.x - tx1);
            dragHandle = (d0 <= d1) ? 0 : 1;
            applyWaveDrag (e.position.x);
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            if (! waveArea.toFloat().expanded (6.0f, 0.0f).contains (e.position))
            {
                setMouseCursor (juce::MouseCursor::NormalCursor);
                return;
            }
            const float tx0 = secToX (trimStart), tx1 = secToX (trimEnd);
            if (std::abs (e.position.x - tx0) <= 6.0f || std::abs (e.position.x - tx1) <= 6.0f)
            {
                setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
                return;
            }
            const double sec = xToSec (e.position.x);
            for (int rIdx = (int) regions.size() - 1; rIdx >= 0; --rIdx)
            {
                const auto& reg = regions[(size_t) rIdx];
                if (std::abs (e.position.x - secToX (reg.startSec)) <= 8.0f
                    || std::abs (e.position.x - secToX (reg.endSec)) <= 8.0f)
                {
                    setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
                    return;
                }
                if (sec >= reg.startSec && sec <= reg.endSec)
                {
                    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
                    return;
                }
            }
            setMouseCursor (juce::MouseCursor::NormalCursor);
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
            {
                trimStart = juce::jlimit (0.0, trimEnd - minGap, sec);
                board.setPadTrim (index, trimStart, trimEnd >= duration - 1.0e-3 ? 0.0 : trimEnd);
            }
            else if (dragHandle == 1)
            {
                trimEnd = juce::jlimit (trimStart + minGap, duration, sec);
                board.setPadTrim (index, trimStart, trimEnd >= duration - 1.0e-3 ? 0.0 : trimEnd);
            }
            else if ((dragHandle == 2 || dragHandle == 3 || dragHandle == 4) && juce::isPositiveAndBelow (selectedRegion, (int) regions.size()))
            {
                auto& reg = regions[(size_t) selectedRegion];
                if (dragHandle == 2)
                {
                    reg.startSec = juce::jlimit (0.0, reg.endSec - minGap, sec);
                }
                else if (dragHandle == 3)
                {
                    reg.endSec = juce::jlimit (reg.startSec + minGap, duration, sec);
                }
                else
                {
                    const double span = juce::jmax (minGap, dragOrigEnd - dragOrigStart);
                    const double nextStart = juce::jlimit (0.0, std::max (0.0, duration - span), dragOrigStart + (sec - dragAnchorSec));
                    reg.startSec = nextStart;
                    reg.endSec = nextStart + span;
                }
                board.setPadRegions (index, regions);
                refreshSectionListLabel();
            }

            notify();
            repaint();
        }

        void refreshSectionListLabel()
        {
            sectionBox.clear (juce::dontSendNotification);
            if (regions.empty())
            {
                sectionBox.addItem ("No sections (click + Section)", 1);
                sectionBox.setSelectedId (1, juce::dontSendNotification);
                return;
            }
            for (int i = 0; i < (int) regions.size(); ++i)
            {
                const auto& r = regions[(size_t) i];
                juce::String lbl = "#" + juce::String (i + 1) + " (" + juce::String (r.startSec, 1) + "-" + juce::String (r.endSec, 1)
                                 + "s" + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::String (r.speed, 2) + "x)";
                sectionBox.addItem (lbl, i + 1);
            }
            if (juce::isPositiveAndBelow (selectedRegion, (int) regions.size()))
                sectionBox.setSelectedId (selectedRegion + 1, juce::dontSendNotification);
        }

        void syncSectionUi()
        {
            refreshSectionListLabel();
            const bool hasSel = juce::isPositiveAndBelow (selectedRegion, (int) regions.size());
            sectionBox.setEnabled (! regions.empty());
            delSecBtn.setEnabled (hasSel);
            addSecBtn.setEnabled ((int) regions.size() < Soundboard::maxRegions);
            secSpeedSlider.setEnabled (hasSel);
            secPitchSlider.setEnabled (hasSel);
            if (hasSel)
            {
                const auto& r = regions[(size_t) selectedRegion];
                secSpeedSlider.setValue (r.speed, juce::dontSendNotification);
                secPitchSlider.setValue (r.pitchSemitones, juce::dontSendNotification);
            }
            else
            {
                secSpeedSlider.setValue (1.0, juce::dontSendNotification);
                secPitchSlider.setValue (0.0, juce::dontSendNotification);
            }
        }

        void syncRouteAndDuckUi()
        {
            const auto cur = board.getPadInfo (index);
            routeDefaultBtn.setToggleState (! cur.customBuses, juce::dontSendNotification);
            for (size_t i = 0; i < activeBusOrder.size() && i < routeBusBtns.size(); ++i)
            {
                const int b = activeBusOrder[i];
                const bool on = cur.customBuses && ((cur.busMask & (1u << b)) != 0);
                routeBusBtns[i]->setToggleState (on, juce::dontSendNotification);
            }
            const int tgtId = (cur.duckTarget == -2) ? 2 : (cur.duckTarget >= 0 ? 10 + cur.duckTarget : 1);
            duckTargetBox.setSelectedId (tgtId, juce::dontSendNotification);
            const int roundedDb = juce::roundToInt (std::abs (cur.duckDb));
            duckDbBox.setSelectedId (duckDbBox.indexOfItemId (roundedDb) >= 0 ? roundedDb : 12, juce::dontSendNotification);
            duckDbBox.setEnabled (cur.duckTarget != -1);
        }

        void notify() { if (onEdit) onEdit(); }

        MixerEngine& engine;
        Soundboard& board;
        int index;
        std::function<void()> onEdit;
        double duration = 1.0, trimStart = 0.0, trimEnd = 1.0;
        double dragAnchorSec = 0.0, dragOrigStart = 0.0, dragOrigEnd = 0.0;
        std::vector<Soundboard::PadInfo::Region> regions;
        int selectedRegion = -1;
        int dragHandle = -1;
        bool wasPlaying = false;
        std::vector<float> minPeaks, maxPeaks;

        juce::TextButton playBtn, normBtn, resetBtn, reverseBtn, addSecBtn, delSecBtn;
        StripKey routeDefaultBtn { "Default" };
        std::vector<int> activeBusOrder;
        std::vector<std::unique_ptr<StripKey>> routeBusBtns;
        juce::ComboBox sectionBox, duckTargetBox, duckDbBox;
        std::array<juce::TextButton, Soundboard::numModes> modeBtns;
        DbSlider volSlider      { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        DbSlider pitchSlider    { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        DbSlider speedSlider    { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        DbSlider fadeInSlider   { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        DbSlider fadeOutSlider  { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        DbSlider secSpeedSlider { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        DbSlider secPitchSlider { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
        juce::Rectangle<int> headerArea, waveArea, timeReadoutArea;
        std::array<juce::Rectangle<int>, 11> rowLabelAreas;
    };
}

void SoundboardPanel::showPadEditor (int index)
{
    for (auto& p : pads)
    {
        if (p->index == index)
        {
            auto editor = std::make_unique<PadTrimEditor> (engine, index, [this]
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

    menu.addSectionHeader ("Sound");
    menu.addItem (loaded ? "Replace sound..." : "Load sound...", [this, index] { loadPad (index); });
    menu.addItem ("Browse Myinstants...", [this, index] { if (onOpenBrowser) onOpenBrowser (index, page); });
    menu.addItem ("Edit sound (trim, speed, pitch)...", loaded, false, [this, index] { showPadEditor (index); });
    menu.addItem ("Rename...", loaded, false, [this, index] { renamePad (index); });
    menu.addSeparator();
    menu.addSectionHeader ("Playback & Look");
    menu.addItem ("Volume...", loaded, false, [this, index] { showPadVolume (index); });
    menu.addSubMenu ("Mode", modes, loaded);
    menu.addSubMenu ("Colour", colours, loaded);
    {
        juce::PopupMenu routeMenu;
        routeMenu.addItem ("Use Soundboard default", true, ! info.customBuses, [this, index, info, changed]
        {
            board.setPadBuses (index, false, info.busMask);
            changed();
        });
        routeMenu.addSeparator();
        for (int b : engine.getBusDisplayOrder())
        {
            if (! engine.getBus (b).active.load())
                continue;
            const bool on = info.customBuses && ((info.busMask & (1u << b)) != 0);
            routeMenu.addItem (engine.getBusName (b), true, on, [this, index, b, info, changed]
            {
                uint32_t mask = info.customBuses ? info.busMask : 0u;
                if (! info.customBuses)
                {
                    for (int bb = 0; bb < kNumBuses; ++bb)
                        if (board.busOn[bb].load())
                            mask |= (1u << bb);
                }
                mask ^= (1u << b);
                board.setPadBuses (index, true, mask);
                changed();
            });
        }
        menu.addSubMenu ("Play on (override)", routeMenu, loaded);
    }
    {
        juce::PopupMenu duckMenu;
        duckMenu.addItem ("Off", true, info.duckTarget == -1, [this, index, info, changed]
        {
            board.setPadDuck (index, -1, info.duckDb);
            changed();
        });
        duckMenu.addItem ("All other strips", true, info.duckTarget == -2, [this, index, info, changed]
        {
            board.setPadDuck (index, -2, info.duckDb);
            changed();
        });
        duckMenu.addSeparator();
        for (int s : engine.getStripDisplayOrder())
            if (engine.getStrip (s).active.load())
                duckMenu.addItem (engine.getStripName (s), true, info.duckTarget == s, [this, index, s, info, changed]
                {
                    board.setPadDuck (index, s, info.duckDb);
                    changed();
                });
        duckMenu.addSeparator();
        duckMenu.addSectionHeader ("Ducking level");
        for (const int db : { 6, 9, 12, 18, 24 })
            duckMenu.addItem ("-" + juce::String (db) + " dB", info.duckTarget != -1,
                              std::abs (info.duckDb + (float) db) < 0.5f, [this, index, db, info, changed]
            {
                board.setPadDuck (index, info.duckTarget == -1 ? -2 : info.duckTarget, -(float) db);
                changed();
            });
        menu.addSubMenu ("Duck strips while playing", duckMenu, loaded);
    }
    menu.addSeparator();
    menu.addItem ("Clear", loaded, false, [this, index, changed] { board.clearPad (index); changed(); });

    juce::Component* target = this;
    for (auto& p : pads)
        if (p->index == index)
            target = p.get();
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target));
}

void SoundboardPanel::setSidebarMode (bool inSidebar)
{
    if (sidebarMode == inSidebar)
        return;
    sidebarMode = inSidebar;
    resized();
    repaint();
}

void SoundboardPanel::paint (juce::Graphics& g)
{
    const bool columnLayout = sidebarMode || getWidth() < minWidth;
    if (! columnLayout)
        Theme::drawFaceplate (g, getLocalBounds().toFloat());   // the bar; in the sidebar it sits on the sidebar itself
    Theme::drawLegend (g, "Page " + juce::String (pageNames[page]) + " (keys 1-0)", padsLegend);
    Theme::drawLegend (g, "Volume", volumeLegend);
    Theme::drawLegend (g, "Play on", sendsLegend);
}

namespace
{
    constexpr int sbRowH = 28, sbPadH = 52, sbKeyW = 60, sbLegendH = 16;
    // Play on: one bus per row when narrow up to 4 buses; two per row past 4 or in wider sidebars.
    int sendsPerRow (int visibleSends, int width)
    {
        if (width >= 380 && visibleSends >= 2)
            return visibleSends > 4 ? 3 : 2;
        return visibleSends > 4 ? 2 : 1;
    }
    int sendRows (int visibleSends, int width)
    {
        const int perRow = sendsPerRow (visibleSends, width);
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
    const bool columnLayout = sidebarMode || getWidth() < minWidth;
    auto r = getLocalBounds().reduced (columnLayout ? 0 : Theme::s3);
    constexpr int rowH = 28;

    tape.setVisible (! columnLayout);
    if (columnLayout)
    {
        // Sidebar column: always keep stacked column layout regardless of sidebar width.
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
        const int perRow = sendsPerRow (visibleSends, r.getWidth());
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
