#include "engine/BuiltInPlugins.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <cmath>

namespace omx
{
namespace
{
    juce::String formatMidiNoteName (float midiFloat)
    {
        const int rounded = juce::roundToInt (midiFloat);
        const int noteClass = ((rounded % 12) + 12) % 12;
        const int octave = (rounded / 12) - 1;
        return juce::String (kNoteNames[noteClass]) + juce::String (octave);
    }

    struct PresetDef
    {
        const char* name;
        int scale;
        float retuneMs;
        float amount;
        float humanize;
        bool formantPreserve;
        float formantShift;
        float transpose;
        float vibDepth;
        float vibRate;
        bool robot;
    };

    constexpr PresetDef kPresets[] {
        { "Natural Vocal",      (int) ScaleType::Chromatic, 35.0f, 0.85f, 0.45f, true,  0.0f,  0.0f, 0.00f, 5.5f, false },
        { "Hard Auto-Tune",     (int) ScaleType::Major,      0.0f, 1.00f, 0.00f, true,  0.0f,  0.0f, 0.00f, 5.5f, false },
        { "Subtle Polish",      (int) ScaleType::Chromatic, 90.0f, 0.60f, 0.70f, true,  0.0f,  0.0f, 0.00f, 5.5f, false },
        { "Robot Monotone",     (int) ScaleType::Chromatic,  0.0f, 1.00f, 0.00f, false, 0.0f,  0.0f, 0.00f, 5.5f, true  },
        { "Deep Voice (-4 st)", (int) ScaleType::Chromatic, 25.0f, 0.80f, 0.35f, false,-2.5f, -4.0f, 0.00f, 5.5f, false },
        { "High Voice (+5 st)", (int) ScaleType::Chromatic, 25.0f, 0.80f, 0.35f, false, 3.0f,  5.0f, 0.05f, 6.0f, false }
    };

    class PitchCorrectionEditor final : public juce::AudioProcessorEditor,
                                        private juce::Timer
    {
    public:
        explicit PitchCorrectionEditor (PitchCorrectionPlugin& p)
            : juce::AudioProcessorEditor (p),
              plugin (p),
              apvts (p.getValueTreeState())
        {
            presetBox.setTitle ("Pitch Correction preset");
            for (int i = 0; i < plugin.getNumPrograms(); ++i)
                presetBox.addItem (plugin.getProgramName (i), i + 1);
            presetBox.setSelectedId (plugin.getCurrentProgram() + 1, juce::dontSendNotification);
            presetBox.onChange = [this]
            {
                const int idx = presetBox.getSelectedId() - 1;
                if (juce::isPositiveAndBelow (idx, plugin.getNumPrograms()))
                    plugin.setCurrentProgram (idx);
            };
            makeClickable (presetBox);
            addAndMakeVisible (presetBox);

            keyBox.setTitle ("Musical key");
            for (int i = 0; i < 12; ++i)
                keyBox.addItem (kNoteNames[i], i + 1);
            makeClickable (keyBox);
            addAndMakeVisible (keyBox);
            keyAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "key", keyBox);

            scaleBox.setTitle ("Musical scale");
            for (int i = 0; i < 9; ++i)
                scaleBox.addItem (kScaleNames[i], i + 1);
            makeClickable (scaleBox);
            addAndMakeVisible (scaleBox);
            scaleAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "scale", scaleBox);

            lowLatButton.setButtonText ("Low latency");
            makeLamp (lowLatButton, "key");
            lowLatButton.setClickingTogglesState (true);
            lowLatButton.setTooltip ("Live low-latency mode (~27 ms @ 48 kHz) vs Full vocal range down to 48 Hz (~43 ms).");
            addAndMakeVisible (lowLatButton);
            lowLatAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "lowLatency", lowLatButton);

            formantButton.setButtonText ("Formant");
            makeLamp (formantButton, "key");
            formantButton.setClickingTogglesState (true);
            formantButton.setTooltip ("Preserve vocal formant envelope during pitch correction.");
            addAndMakeVisible (formantButton);
            formantAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "formantPreserve", formantButton);

            robotButton.setButtonText ("Robot");
            makeLamp (robotButton, "key");
            robotButton.setClickingTogglesState (true);
            robotButton.setTooltip ("Lock vocals onto a single monotone pitch set by Key.");
            addAndMakeVisible (robotButton);
            robotAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "robotMode", robotButton);

            for (int i = 0; i < 12; ++i)
            {
                auto& k = noteKeys[(size_t) i];
                k.setButtonText (kNoteNames[i]);
                makeLamp (k, "key");
                k.setClickingTogglesState (true);
                addAndMakeVisible (k);
                noteAttaches[(size_t) i] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
                    apvts, "note_" + juce::String (i), k);
            }

            addKnob (0, "Retune",   "retuneSpeed",  " ms");
            addKnob (1, "Amount",   "amount",       " %");
            addKnob (2, "Humanize", "humanize",     " %");
            addKnob (3, "Formant",  "formantShift", " st");
            addKnob (4, "Mix",      "mix",          " %");
            addKnob (5, "Shift",    "transpose",    " st");
            addKnob (6, "Vibrato",  "vibratoDepth", " %");
            addKnob (7, "Vib Rate", "vibratoRate",  " Hz");
            addKnob (8, "A4 Ref",   "refHz",        " Hz");

            setSize (540, 420);
            startTimerHz (30);
        }

        ~PitchCorrectionEditor() override
        {
            stopTimer();
            plugin.editorBeingDeleted (this);
        }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.fillAll (t.panel);

            // Pitch meter card
            const auto meter = meterBounds.toFloat();
            g.setColour (t.meterWell);
            g.fillRoundedRectangle (meter, Theme::controlRadius);
            g.setColour (t.line);
            g.drawRoundedRectangle (meter.reduced (0.5f), Theme::controlRadius, 1.0f);

            const auto& c = plugin.getActiveCorrector();
            const float conf = c.voicedConfidence.load (std::memory_order_relaxed);
            const bool voiced = conf >= 0.7f;
            const float detMidi = c.detectedMidiNote.load (std::memory_order_relaxed);
            const float corMidi = c.correctedMidiNote.load (std::memory_order_relaxed);
            const float cents = c.centsError.load (std::memory_order_relaxed);

            auto inner = meterBounds.reduced (12, 8);
            auto topRow = inner.removeFromTop (24);

            g.setFont (Theme::ui (11.5f, true));
            g.setColour (voiced ? t.accent : t.textFaint);
            g.drawText (voiced ? "VOICED" : "IDLE", topRow.removeFromLeft (60), juce::Justification::centredLeft);

            g.setFont (Theme::mono (14.0f));
            g.setColour (voiced ? t.text : t.textDim);
            const auto noteReadout = voiced
                ? (formatMidiNoteName (detMidi) + "  ->  " + formatMidiNoteName (corMidi))
                : juce::String ("--  ->  --");
            g.drawText (noteReadout, topRow.removeFromLeft (200), juce::Justification::centred);

            const juce::String centStr = voiced
                ? ((cents >= 0.0f ? "+" : "") + juce::String (juce::roundToInt (cents)) + " ct")
                : juce::String ("0 ct");
            g.setColour (t.textDim);
            g.drawText (centStr, topRow, juce::Justification::centredRight);

            // Cents correction bar (-200..+200 cents visual range)
            inner.removeFromTop (6);
            auto bar = inner.removeFromTop (12).toFloat();
            g.setColour (t.raised);
            g.fillRoundedRectangle (bar, 3.0f);
            const float cx = bar.getCentreX();
            g.setColour (t.line);
            g.fillRect (cx - 0.5f, bar.getY(), 1.0f, bar.getHeight());
            if (voiced)
            {
                const float norm = juce::jlimit (-1.0f, 1.0f, cents / 100.0f);
                const float x2 = cx + norm * (bar.getWidth() * 0.48f);
                const auto fill = juce::Rectangle<float> (std::min (cx, x2), bar.getY() + 2.0f,
                                                          std::max (2.0f, std::abs (x2 - cx)), bar.getHeight() - 4.0f);
                g.setColour (t.accent);
                g.fillRoundedRectangle (fill, 2.0f);
            }

            // Knob labels
            g.setFont (Theme::ui (11.0f, true));
            g.setColour (t.textFaint);
            for (int i = 0; i < 9; ++i)
            {
                if (knobs[(size_t) i] != nullptr)
                {
                    auto lbl = knobs[(size_t) i]->getBounds().withHeight (15).translated (0, -15);
                    g.drawText (knobLabels[(size_t) i].toUpperCase(), lbl, juce::Justification::centred);
                }
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (14);

            // Top bar: Preset, Key, Scale, Low-latency
            auto top = r.removeFromTop (26);
            presetBox.setBounds (top.removeFromLeft (144));
            top.removeFromLeft (6);
            keyBox.setBounds (top.removeFromLeft (58));
            top.removeFromLeft (6);
            scaleBox.setBounds (top.removeFromLeft (142));
            top.removeFromLeft (6);
            lowLatButton.setBounds (top);
            r.removeFromTop (10);

            // Pitch monitor card
            meterBounds = r.removeFromTop (62);
            r.removeFromTop (10);

            // 12-note scale keys + Formant / Robot switches
            auto notesRow = r.removeFromTop (24);
            const int noteW = (notesRow.getWidth() - 11 * 3) / 12;
            for (int i = 0; i < 12; ++i)
            {
                noteKeys[(size_t) i].setBounds (notesRow.removeFromLeft (noteW));
                notesRow.removeFromLeft (3);
            }
            r.removeFromTop (8);

            auto modeRow = r.removeFromTop (24);
            formantButton.setBounds (modeRow.removeFromLeft (96));
            modeRow.removeFromLeft (8);
            robotButton.setBounds (modeRow.removeFromLeft (84));
            r.removeFromTop (12);

            // Top row: 5 knobs, Bottom row: 4 knobs
            const int rowH = (r.getHeight() - 8) / 2;
            const int counts[2] { 5, 4 };
            int idx = 0;
            for (int row = 0; row < 2; ++row)
            {
                auto rowArea = r.removeFromTop (rowH);
                rowArea.removeFromTop (15);
                const int n = counts[row];
                const int kw = rowArea.getWidth() / n;
                for (int col = 0; col < n; ++col)
                {
                    auto cell = rowArea.removeFromLeft (kw).reduced (5, 2);
                    if (auto* k = knobs[(size_t) idx++].get())
                        k->setBounds (cell);
                }
                r.removeFromTop (8);
            }
        }

    private:
        void timerCallback() override { repaint (meterBounds); }

        void addKnob (int idx, const juce::String& label, const juce::String& paramId, const juce::String& suffix)
        {
            knobLabels[(size_t) idx] = label;
            auto s = std::make_unique<DbSlider> (juce::Slider::RotaryVerticalDrag, juce::Slider::TextBoxBelow);
            s->setTextValueSuffix (suffix);
            s->setTitle (label);
            makeClickable (*s);
            addAndMakeVisible (*s);
            knobAttaches[(size_t) idx] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, paramId, *s);
            knobs[(size_t) idx] = std::move (s);
        }

        PitchCorrectionPlugin& plugin;
        juce::AudioProcessorValueTreeState& apvts;

        juce::ComboBox presetBox, keyBox, scaleBox;
        StripKey lowLatButton { "Low latency" }, formantButton { "Formant" }, robotButton { "Robot" };
        std::array<StripKey, 12> noteKeys;
        std::array<std::unique_ptr<DbSlider>, 9> knobs;
        std::array<juce::String, 9> knobLabels;

        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> keyAttach, scaleAttach;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> lowLatAttach, formantAttach, robotAttach;
        std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 12> noteAttaches;
        std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 9> knobAttaches;

        juce::Rectangle<int> meterBounds;
    };

    struct VcPresetDef
    {
        const char* name;
        int mode;
        float drive;
        float tone;
        float band;
        float grit;
        float noise;
        float mix;
        float outputDb;
    };

    constexpr VcPresetDef kVoiceChangerPresets[] {
        { "AM Broadcast",     0, 0.42f, -0.05f, 0.55f, 0.12f, 0.14f, 1.0f,  0.0f },
        { "Bullhorn",         1, 0.72f,  0.25f, 0.42f, 0.18f, 0.04f, 1.0f, -1.5f },
        { "Comms Walkie",     2, 0.55f,  0.15f, 0.35f, 0.22f, 0.24f, 1.0f,  0.0f },
        { "Classic Phone",    3, 0.28f,  0.00f, 0.50f, 0.10f, 0.03f, 1.0f,  0.5f },
        { "Studio Intercom",  4, 0.32f, -0.10f, 0.65f, 0.05f, 0.02f, 0.90f, 0.0f },
        { "8-Bit Lo-Fi",      5, 0.35f, -0.15f, 0.70f, 0.78f, 0.08f, 1.0f,  0.0f }
    };

    class VoiceChangerEditor final : public juce::AudioProcessorEditor
    {
    public:
        explicit VoiceChangerEditor (VoiceChangerPlugin& p)
            : juce::AudioProcessorEditor (p),
              plugin (p),
              apvts (p.getValueTreeState())
        {
            presetBox.setTitle ("Voice Changer preset");
            for (int i = 0; i < plugin.getNumPrograms(); ++i)
                presetBox.addItem (plugin.getProgramName (i), i + 1);
            presetBox.setSelectedId (plugin.getCurrentProgram() + 1, juce::dontSendNotification);
            presetBox.onChange = [this]
            {
                const int idx = presetBox.getSelectedId() - 1;
                if (juce::isPositiveAndBelow (idx, plugin.getNumPrograms()))
                    plugin.setCurrentProgram (idx);
            };
            makeClickable (presetBox);
            addAndMakeVisible (presetBox);

            modeBox.setTitle ("Voice Changer mode");
            for (int i = 0; i < kNumVoiceChangerModes; ++i)
                modeBox.addItem (kVoiceChangerModeNames[i], i + 1);
            makeClickable (modeBox);
            addAndMakeVisible (modeBox);
            modeAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "mode", modeBox);

            addKnob (0, "Drive",     "drive",     " %");
            addKnob (1, "Tone",      "tone",      " %");
            addKnob (2, "Band",      "bandwidth", " %");
            addKnob (3, "Grit",      "grit",      " %");
            addKnob (4, "Static",    "noise",     " %");
            addKnob (5, "Mix",       "mix",       " %");
            addKnob (6, "Output",    "outputDb",  " dB");

            setSize (460, 310);
        }

        ~VoiceChangerEditor() override
        {
            plugin.editorBeingDeleted (this);
        }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.fillAll (t.panel);

            g.setFont (Theme::ui (11.5f, true));
            g.setColour (t.textDim);
            g.drawText ("RADIO & MEGAPHONE VOICE CHANGER", headerLabelBounds, juce::Justification::centredLeft);

            g.setFont (Theme::ui (10.5f, true));
            g.setColour (t.textFaint);
            for (int i = 0; i < 7; ++i)
            {
                if (knobs[(size_t) i] != nullptr)
                {
                    auto lbl = knobs[(size_t) i]->getBounds().withHeight (15).translated (0, -15);
                    g.drawText (knobLabels[(size_t) i].toUpperCase(), lbl, juce::Justification::centred);
                }
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (14);
            headerLabelBounds = r.removeFromTop (18);
            r.removeFromTop (6);

            auto top = r.removeFromTop (28);
            const int half = (top.getWidth() - 8) / 2;
            presetBox.setBounds (top.removeFromLeft (half));
            top.removeFromLeft (8);
            modeBox.setBounds (top);
            r.removeFromTop (14);

            const int rowH = (r.getHeight() - 8) / 2;
            const int counts[2] { 4, 3 };
            int idx = 0;
            for (int row = 0; row < 2; ++row)
            {
                auto rowArea = r.removeFromTop (rowH);
                rowArea.removeFromTop (15);
                const int n = counts[row];
                const int kw = rowArea.getWidth() / n;
                for (int col = 0; col < n; ++col)
                {
                    auto cell = rowArea.removeFromLeft (kw).reduced (6, 2);
                    if (auto* k = knobs[(size_t) idx++].get())
                        k->setBounds (cell);
                }
                r.removeFromTop (8);
            }
        }

    private:
        void addKnob (int idx, const juce::String& label, const juce::String& paramId, const juce::String& suffix)
        {
            knobLabels[(size_t) idx] = label;
            auto s = std::make_unique<DbSlider> (juce::Slider::RotaryVerticalDrag, juce::Slider::TextBoxBelow);
            s->setTextValueSuffix (suffix);
            s->setTitle (label);
            makeClickable (*s);
            addAndMakeVisible (*s);
            knobAttaches[(size_t) idx] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, paramId, *s);
            knobs[(size_t) idx] = std::move (s);
        }

        VoiceChangerPlugin& plugin;
        juce::AudioProcessorValueTreeState& apvts;
        juce::ComboBox presetBox, modeBox;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAttach;
        std::array<std::unique_ptr<DbSlider>, 7> knobs;
        std::array<juce::String, 7> knobLabels;
        std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 7> knobAttaches;
        juce::Rectangle<int> headerLabelBounds;
    };

    //==============================================================================
    struct DelayPresetDef
    {
        const char* name;
        float timeMs, bpm, feedback, hpfHz, lpfHz, duck, mix, outputDb;
        bool bpmSync, pingPong;
        int div;
    };

    constexpr DelayPresetDef kDelayPresets[] {
        { "Slapback Vocal",       115.0f, 120.0f, 18.0f, 220.0f, 4800.0f, 25.0f, 22.0f, 0.0f, false, false, 3 },
        { "Ping-Pong Quarter",    380.0f, 120.0f, 44.0f, 180.0f, 5600.0f, 15.0f, 32.0f, 0.0f, true,  true,  3 },
        { "Dub Tape Echo",        420.0f, 120.0f, 68.0f, 260.0f, 2600.0f,  0.0f, 38.0f, 0.0f, false, true,  2 },
        { "Dramatic Comedy Echo", 260.0f, 120.0f, 76.0f, 140.0f, 7200.0f,  0.0f, 45.0f, 0.0f, false, true,  3 },
        { "Ducked Studio Space",  340.0f, 120.0f, 42.0f, 240.0f, 4200.0f, 70.0f, 34.0f, 0.0f, true,  false, 1 }
    };

    class SaturationEditor final : public juce::AudioProcessorEditor
    {
    public:
        explicit SaturationEditor (SaturationPlugin& plugin) : juce::AudioProcessorEditor (plugin)
        {
            auto& tree = plugin.getValueTreeState();
            mode.addItemList ({ "Tube", "Tape", "Console" }, 1);
            mode.setTitle ("Saturation style");
            addAndMakeVisible (mode);
            modeLink = std::make_unique<Tree::ComboBoxAttachment> (tree, "mode", mode);
            const char* ids[] { "drive", "tone", "mix", "outputDb" };
            for (size_t i = 0; i < knobs.size(); ++i)
            {
                auto& knob = knobs[i];
                knob.setTitle (names[i]);
                knob.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
                knob.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 78, 22);
                addAndMakeVisible (knob);
                links[i] = std::make_unique<Tree::SliderAttachment> (tree, ids[i], knob);
                knob.setTextValueSuffix (i == 0 || i == 3 ? " dB" : " %");
            }
            setSize (440, 200);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced (14);
            mode.setBounds (area.removeFromTop (28).removeFromRight (155));
            area.removeFromTop (33);
            const int w = area.getWidth() / 4;
            for (auto& knob : knobs) knob.setBounds (area.removeFromLeft (w).reduced (3, 0));
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (Theme::p().panel);
            g.setColour (Theme::p().text);
            g.setFont (Theme::ui (13.0f, true));
            g.drawText ("ANALOG SATURATION", 14, 14, 210, 28, juce::Justification::centredLeft);
            g.setColour (Theme::p().textDim);
            g.setFont (Theme::ui (11.0f, true));
            for (size_t i = 0; i < knobs.size(); ++i)
                g.drawText (names[i], knobs[i].getBounds().withHeight (18).translated (0, -18), juce::Justification::centred);
        }

    private:
        using Tree = juce::AudioProcessorValueTreeState;
        const char* names[4] { "Drive", "Tone", "Mix", "Output" };
        juce::ComboBox mode;
        std::array<DbSlider, 4> knobs;
        std::unique_ptr<Tree::ComboBoxAttachment> modeLink;
        std::array<std::unique_ptr<Tree::SliderAttachment>, 4> links;
    };

    class DelayEditor final : public juce::AudioProcessorEditor
    {
    public:
        explicit DelayEditor (DelayPlugin& p)
            : juce::AudioProcessorEditor (p), plugin (p), apvts (p.getValueTreeState())
        {
            presetBox.setTitle ("Studio Echo preset");
            for (int i = 0; i < plugin.getNumPrograms(); ++i)
                presetBox.addItem (plugin.getProgramName (i), i + 1);
            presetBox.setSelectedId (plugin.getCurrentProgram() + 1, juce::dontSendNotification);
            presetBox.onChange = [this]
            {
                const int idx = presetBox.getSelectedId() - 1;
                if (juce::isPositiveAndBelow (idx, plugin.getNumPrograms()))
                    plugin.setCurrentProgram (idx);
            };
            makeClickable (presetBox);
            addAndMakeVisible (presetBox);

            divBox.setTitle ("Beat division");
            for (int i = 0; i < 6; ++i)
                divBox.addItem (kDelayDivisionNames[i], i + 1);
            makeClickable (divBox);
            addAndMakeVisible (divBox);
            divAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "division", divBox);

            syncBtn.setButtonText ("BPM Sync");
            makeLamp (syncBtn, "key");
            syncBtn.setClickingTogglesState (true);
            addAndMakeVisible (syncBtn);
            syncAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "bpmSync", syncBtn);

            ppBtn.setButtonText ("Ping-Pong");
            makeLamp (ppBtn, "key");
            ppBtn.setClickingTogglesState (true);
            addAndMakeVisible (ppBtn);
            ppAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "pingPong", ppBtn);

            addKnob (0, "Time",     "timeMs",   " ms");
            addKnob (1, "BPM",      "bpm",      " bpm");
            addKnob (2, "Feedback", "feedback", " %");
            addKnob (3, "Duck",     "duck",     " %");
            addKnob (4, "HPF",      "hpfHz",    " Hz");
            addKnob (5, "LPF",      "lpfHz",    " Hz");
            addKnob (6, "Mix",      "mix",      " %");
            addKnob (7, "Output",   "outputDb", " dB");

            setSize (500, 320);
        }

        ~DelayEditor() override { plugin.editorBeingDeleted (this); }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.fillAll (t.panel);
            g.setFont (Theme::ui (11.5f, true));
            g.setColour (t.textDim);
            g.drawText ("STUDIO ECHO & PING-PONG DELAY", headerLabelBounds, juce::Justification::centredLeft);

            g.setFont (Theme::ui (10.5f, true));
            g.setColour (t.textFaint);
            for (int i = 0; i < 8; ++i)
                if (knobs[(size_t) i] != nullptr)
                    g.drawText (knobLabels[(size_t) i].toUpperCase(),
                                knobs[(size_t) i]->getBounds().withHeight (15).translated (0, -15),
                                juce::Justification::centred);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (14);
            headerLabelBounds = r.removeFromTop (18);
            r.removeFromTop (6);
            auto top = r.removeFromTop (28);
            presetBox.setBounds (top.removeFromLeft (150)); top.removeFromLeft (6);
            syncBtn.setBounds (top.removeFromLeft (86));    top.removeFromLeft (6);
            ppBtn.setBounds (top.removeFromLeft (86));      top.removeFromLeft (6);
            divBox.setBounds (top);
            r.removeFromTop (14);

            const int rowH = (r.getHeight() - 8) / 2;
            int idx = 0;
            for (int row = 0; row < 2; ++row)
            {
                auto rowArea = r.removeFromTop (rowH);
                rowArea.removeFromTop (15);
                const int kw = rowArea.getWidth() / 4;
                for (int col = 0; col < 4; ++col)
                    if (auto* k = knobs[(size_t) idx++].get())
                        k->setBounds (rowArea.removeFromLeft (kw).reduced (5, 2));
                r.removeFromTop (8);
            }
        }

    private:
        void addKnob (int idx, const juce::String& label, const juce::String& paramId, const juce::String& suffix)
        {
            knobLabels[(size_t) idx] = label;
            auto s = std::make_unique<DbSlider> (juce::Slider::RotaryVerticalDrag, juce::Slider::TextBoxBelow);
            s->setTextValueSuffix (suffix);
            s->setTitle (label);
            makeClickable (*s);
            addAndMakeVisible (*s);
            knobAttaches[(size_t) idx] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, paramId, *s);
            knobs[(size_t) idx] = std::move (s);
        }

        DelayPlugin& plugin;
        juce::AudioProcessorValueTreeState& apvts;
        juce::ComboBox presetBox, divBox;
        StripKey syncBtn { "BPM Sync" }, ppBtn { "Ping-Pong" };
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> divAttach;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> syncAttach, ppAttach;
        std::array<std::unique_ptr<DbSlider>, 8> knobs;
        std::array<juce::String, 8> knobLabels;
        std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 8> knobAttaches;
        juce::Rectangle<int> headerLabelBounds;
    };

    //==============================================================================
    struct HarmonyPresetDef
    {
        const char* name;
        bool v1On, v2On, smart, formant;
        float v1St, v1Lvl, v1Pan, v2St, v2Lvl, v2Pan, dblAmt, dblMs, dry, mix;
    };

    constexpr HarmonyPresetDef kHarmonyPresets[] {
        { "Wide Pop Doubler",    false, false, true, true,  4.0f, 50.0f, -45.0f,  7.0f, 40.0f, 45.0f, 75.0f, 14.0f, 100.0f,  75.0f },
        { "High 3rd Harmony",    true,  false, true, true,  4.0f, 58.0f, -35.0f,  7.0f, 45.0f, 45.0f, 25.0f, 12.0f, 100.0f,  70.0f },
        { "Fifths Stack",        true,  true,  true, true,  7.0f, 55.0f, -55.0f, -5.0f, 50.0f, 55.0f, 30.0f, 14.0f, 100.0f,  70.0f },
        { "Sub Octave + Air",    true,  true,  false, false, -12.0f, 52.0f, 0.0f, 12.0f, 28.0f,  0.0f, 35.0f, 16.0f, 100.0f,  68.0f },
        { "Choir Chord (+3/+5)", true,  true,  true, true,  4.0f, 60.0f, -65.0f,  7.0f, 58.0f, 65.0f, 55.0f, 18.0f,  95.0f,  80.0f }
    };

    class HarmonyEditor final : public juce::AudioProcessorEditor
    {
    public:
        explicit HarmonyEditor (HarmonyPlugin& p)
            : juce::AudioProcessorEditor (p), plugin (p), apvts (p.getValueTreeState())
        {
            presetBox.setTitle ("Vocal Harmony preset");
            for (int i = 0; i < plugin.getNumPrograms(); ++i)
                presetBox.addItem (plugin.getProgramName (i), i + 1);
            presetBox.setSelectedId (plugin.getCurrentProgram() + 1, juce::dontSendNotification);
            presetBox.onChange = [this]
            {
                const int idx = presetBox.getSelectedId() - 1;
                if (juce::isPositiveAndBelow (idx, plugin.getNumPrograms()))
                    plugin.setCurrentProgram (idx);
            };
            makeClickable (presetBox);
            addAndMakeVisible (presetBox);

            keyBox.setTitle ("Key");
            for (int i = 0; i < 12; ++i)
                keyBox.addItem (kNoteNames[i], i + 1);
            makeClickable (keyBox);
            addAndMakeVisible (keyBox);
            keyAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "key", keyBox);

            scaleBox.setTitle ("Scale");
            for (int i = 0; i < 8; ++i)
                scaleBox.addItem (kScaleNames[i], i + 1);
            makeClickable (scaleBox);
            addAndMakeVisible (scaleBox);
            scaleAttach = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (apvts, "scale", scaleBox);

            auto wireLamp = [this] (StripKey& b, const char* id, std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>& att)
            {
                makeLamp (b, "key");
                b.setClickingTogglesState (true);
                addAndMakeVisible (b);
                att = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, id, b);
            };
            wireLamp (v1Btn, "v1Enabled", v1Attach);
            wireLamp (v2Btn, "v2Enabled", v2Attach);
            wireLamp (smartBtn, "smartScale", smartAttach);
            wireLamp (formantBtn, "formantPreserve", formantAttach);

            addKnob (0, "V1 Shift", "v1Interval",    " st");
            addKnob (1, "V1 Level", "v1Level",       " %");
            addKnob (2, "V1 Pan",   "v1Pan",         "");
            addKnob (3, "V2 Shift", "v2Interval",    " st");
            addKnob (4, "V2 Level", "v2Level",       " %");
            addKnob (5, "Doubler",  "doublerAmount", " %");
            addKnob (6, "Spread",   "doublerMs",     " ms");
            addKnob (7, "Dry",      "dryLevel",      " %");
            addKnob (8, "Mix",      "mix",           " %");

            setSize (540, 340);
        }

        ~HarmonyEditor() override { plugin.editorBeingDeleted (this); }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.fillAll (t.panel);
            g.setFont (Theme::ui (11.5f, true));
            g.setColour (t.textDim);
            g.drawText ("VOCAL HARMONY & STEREO DOUBLER", headerLabelBounds, juce::Justification::centredLeft);

            g.setFont (Theme::ui (10.5f, true));
            g.setColour (t.textFaint);
            for (int i = 0; i < 9; ++i)
                if (knobs[(size_t) i] != nullptr)
                    g.drawText (knobLabels[(size_t) i].toUpperCase(),
                                knobs[(size_t) i]->getBounds().withHeight (15).translated (0, -15),
                                juce::Justification::centred);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (14);
            headerLabelBounds = r.removeFromTop (18);
            r.removeFromTop (6);
            auto top = r.removeFromTop (28);
            presetBox.setBounds (top.removeFromLeft (160)); top.removeFromLeft (6);
            keyBox.setBounds (top.removeFromLeft (62));      top.removeFromLeft (6);
            scaleBox.setBounds (top.removeFromLeft (120));   top.removeFromLeft (6);
            v1Btn.setBounds (top.removeFromLeft (38));       top.removeFromLeft (4);
            v2Btn.setBounds (top.removeFromLeft (38));       top.removeFromLeft (4);
            smartBtn.setBounds (top);
            r.removeFromTop (6);
            auto sub = r.removeFromTop (24);
            formantBtn.setBounds (sub.removeFromLeft (90));
            r.removeFromTop (10);

            const int rowH = (r.getHeight() - 8) / 2;
            const int counts[2] { 5, 4 };
            int idx = 0;
            for (int row = 0; row < 2; ++row)
            {
                auto rowArea = r.removeFromTop (rowH);
                rowArea.removeFromTop (15);
                const int n = counts[row];
                const int kw = rowArea.getWidth() / n;
                for (int col = 0; col < n; ++col)
                    if (auto* k = knobs[(size_t) idx++].get())
                        k->setBounds (rowArea.removeFromLeft (kw).reduced (4, 2));
                r.removeFromTop (8);
            }
        }

    private:
        void addKnob (int idx, const juce::String& label, const juce::String& paramId, const juce::String& suffix)
        {
            knobLabels[(size_t) idx] = label;
            auto s = std::make_unique<DbSlider> (juce::Slider::RotaryVerticalDrag, juce::Slider::TextBoxBelow);
            s->setTextValueSuffix (suffix);
            s->setTitle (label);
            makeClickable (*s);
            addAndMakeVisible (*s);
            knobAttaches[(size_t) idx] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, paramId, *s);
            knobs[(size_t) idx] = std::move (s);
        }

        HarmonyPlugin& plugin;
        juce::AudioProcessorValueTreeState& apvts;
        juce::ComboBox presetBox, keyBox, scaleBox;
        StripKey v1Btn { "V1" }, v2Btn { "V2" }, smartBtn { "Scale" }, formantBtn { "Formant" };
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> keyAttach, scaleAttach;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> v1Attach, v2Attach, smartAttach, formantAttach;
        std::array<std::unique_ptr<DbSlider>, 9> knobs;
        std::array<juce::String, 9> knobLabels;
        std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 9> knobAttaches;
        juce::Rectangle<int> headerLabelBounds;
    };
}

//==============================================================================

void registerBuiltInPluginFormats (juce::AudioPluginFormatManager& manager)
{
    for (auto* f : manager.getFormats())
        if (f->getName() == kBuiltInFormatName)
            return;
    manager.addFormat (std::make_unique<BuiltInPluginFormat>());
}

juce::Array<juce::PluginDescription> getBuiltInPluginDescriptions()
{
    juce::Array<juce::PluginDescription> out;
    out.add (PitchCorrectionPlugin::description());
    out.add (VoiceChangerPlugin::description());
    out.add (DelayPlugin::description());
    out.add (HarmonyPlugin::description());
    out.add (SaturationPlugin::description());
    return out;
}

bool isBuiltInPluginDescription (const juce::PluginDescription& desc) noexcept
{
    return desc.pluginFormatName == kBuiltInFormatName
        || desc.fileOrIdentifier.startsWithIgnoreCase ("openmix://");
}

//==============================================================================

void BuiltInPluginFormat::findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>& results,
                                                 const juce::String& fileOrIdentifier)
{
    if (fileOrIdentifier == kPitchCorrectionId)
        results.add (std::make_unique<juce::PluginDescription> (PitchCorrectionPlugin::description()));
    else if (fileOrIdentifier == kVoiceChangerId)
        results.add (std::make_unique<juce::PluginDescription> (VoiceChangerPlugin::description()));
    else if (fileOrIdentifier == kSaturationId)
        results.add (std::make_unique<juce::PluginDescription> (SaturationPlugin::description()));
    else if (fileOrIdentifier == kDelayId)
        results.add (std::make_unique<juce::PluginDescription> (DelayPlugin::description()));
    else if (fileOrIdentifier == kVocalHarmonyId)
        results.add (std::make_unique<juce::PluginDescription> (HarmonyPlugin::description()));
}

bool BuiltInPluginFormat::fileMightContainThisPluginType (const juce::String& fileOrIdentifier)
{
    return fileOrIdentifier == kPitchCorrectionId || fileOrIdentifier == kVoiceChangerId
        || fileOrIdentifier == kSaturationId || fileOrIdentifier == kDelayId || fileOrIdentifier == kVocalHarmonyId;
}

juce::String BuiltInPluginFormat::getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier)
{
    if (fileOrIdentifier == kPitchCorrectionId) return "Pitch Correction";
    if (fileOrIdentifier == kVoiceChangerId)    return "Voice Changer";
    if (fileOrIdentifier == kSaturationId)      return "Analog Saturation";
    if (fileOrIdentifier == kDelayId)           return "Studio Echo";
    if (fileOrIdentifier == kVocalHarmonyId)    return "Vocal Harmony";
    return {};
}

bool BuiltInPluginFormat::doesPluginStillExist (const juce::PluginDescription& desc)
{
    return fileMightContainThisPluginType (desc.fileOrIdentifier);
}

void BuiltInPluginFormat::createPluginInstance (const juce::PluginDescription& desc,
                                                double initialSampleRate,
                                                int initialBufferSize,
                                                PluginCreationCallback callback)
{
    const double sr = initialSampleRate > 0.0 ? initialSampleRate : 48000.0;
    const int bs = initialBufferSize > 0 ? initialBufferSize : 512;

    if (desc.fileOrIdentifier == kPitchCorrectionId)
    {
        auto plugin = std::make_unique<PitchCorrectionPlugin>();
        plugin->prepareToPlay (sr, bs);
        callback (std::move (plugin), {});
        return;
    }
    if (desc.fileOrIdentifier == kVoiceChangerId)
    {
        auto plugin = std::make_unique<VoiceChangerPlugin>();
        plugin->prepareToPlay (sr, bs);
        callback (std::move (plugin), {});
        return;
    }
    if (desc.fileOrIdentifier == kSaturationId)
    {
        auto plugin = std::make_unique<SaturationPlugin>();
        plugin->prepareToPlay (sr, bs);
        callback (std::move (plugin), {});
        return;
    }
    if (desc.fileOrIdentifier == kDelayId)
    {
        auto plugin = std::make_unique<DelayPlugin>();
        plugin->prepareToPlay (sr, bs);
        callback (std::move (plugin), {});
        return;
    }
    if (desc.fileOrIdentifier == kVocalHarmonyId)
    {
        auto plugin = std::make_unique<HarmonyPlugin>();
        plugin->prepareToPlay (sr, bs);
        callback (std::move (plugin), {});
        return;
    }

    callback (nullptr, "Unknown built-in plugin: " + desc.fileOrIdentifier);
}

//==============================================================================

juce::PluginDescription PitchCorrectionPlugin::description()
{
    juce::PluginDescription d;
    d.name = "Pitch Correction";
    d.descriptiveName = "Real-time vocal pitch correction with humanizer and formant control";
    d.pluginFormatName = kBuiltInFormatName;
    d.category = "Pitch Shift";
    d.manufacturerName = "OpenMix";
    d.version = JUCE_APPLICATION_VERSION_STRING;
    d.fileOrIdentifier = kPitchCorrectionId;
    d.uniqueId = 0x4f4d5850;
    d.deprecatedUid = d.uniqueId;
    d.isInstrument = false;
    d.numInputChannels = 2;
    d.numOutputChannels = 2;
    d.hasSharedContainer = false;
    return d;
}

juce::AudioProcessorValueTreeState::ParameterLayout PitchCorrectionPlugin::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    juce::StringArray keys;
    for (const auto* n : kNoteNames) keys.add (n);
    juce::StringArray scales;
    for (const auto* s : kScaleNames) scales.add (s);

    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID ("key", 1), "Key", keys, 0));
    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID ("scale", 1), "Scale", scales, 0));

    for (int i = 0; i < 12; ++i)
        params.push_back (std::make_unique<juce::AudioParameterBool> (
            juce::ParameterID ("note_" + juce::String (i), 1), "Note " + juce::String (kNoteNames[i]), true));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("retuneSpeed", 1), "Retune Speed",
        juce::NormalisableRange<float> (0.0f, 400.0f, 1.0f, 0.55f), 20.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("amount", 1), "Amount",
        juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 100.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("humanize", 1), "Humanize",
        juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 25.0f));
    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID ("formantPreserve", 1), "Formant Preserve", true));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("formantShift", 1), "Formant Shift",
        juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("transpose", 1), "Transpose",
        juce::NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("vibratoDepth", 1), "Vibrato Depth",
        juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 0.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("vibratoRate", 1), "Vibrato Rate",
        juce::NormalisableRange<float> (0.5f, 12.0f, 0.1f), 5.5f));
    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID ("robotMode", 1), "Robot Mode", false));
    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID ("lowLatency", 1), "Low Latency", true));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("refHz", 1), "A4 Ref",
        juce::NormalisableRange<float> (415.0f, 465.0f, 0.5f), 440.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("mix", 1), "Mix",
        juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 100.0f));

    return { params.begin(), params.end() };
}

PitchCorrectionPlugin::PitchCorrectionPlugin()
    : AudioPluginInstance (BusesProperties()
                               .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                               .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PitchCorrectionState", createParameterLayout())
{
    pKey             = apvts.getRawParameterValue ("key");
    pScale           = apvts.getRawParameterValue ("scale");
    for (int i = 0; i < 12; ++i)
        pNotes[(size_t) i] = apvts.getRawParameterValue ("note_" + juce::String (i));
    pRetune          = apvts.getRawParameterValue ("retuneSpeed");
    pAmount          = apvts.getRawParameterValue ("amount");
    pHumanize        = apvts.getRawParameterValue ("humanize");
    pFormantPreserve = apvts.getRawParameterValue ("formantPreserve");
    pFormantShift    = apvts.getRawParameterValue ("formantShift");
    pTranspose       = apvts.getRawParameterValue ("transpose");
    pVibDepth        = apvts.getRawParameterValue ("vibratoDepth");
    pVibRate         = apvts.getRawParameterValue ("vibratoRate");
    pRobot           = apvts.getRawParameterValue ("robotMode");
    pLowLatency      = apvts.getRawParameterValue ("lowLatency");
    pRefHz           = apvts.getRawParameterValue ("refHz");
    pMix             = apvts.getRawParameterValue ("mix");

    apvts.addParameterListener ("key", this);
    apvts.addParameterListener ("scale", this);
    apvts.addParameterListener ("lowLatency", this);
    for (int i = 0; i < 12; ++i)
        apvts.addParameterListener ("note_" + juce::String (i), this);

    correctorLowLat.prepare (48000.0, true);
    correctorFullRange.prepare (48000.0, false);
    setLatencySamples (correctorLowLat.getLatencySamples());
}

PitchCorrectionPlugin::~PitchCorrectionPlugin()
{
    cancelPendingUpdate();
    apvts.removeParameterListener ("key", this);
    apvts.removeParameterListener ("scale", this);
    apvts.removeParameterListener ("lowLatency", this);
    for (int i = 0; i < 12; ++i)
        apvts.removeParameterListener ("note_" + juce::String (i), this);
}

void PitchCorrectionPlugin::parameterChanged (const juce::String& parameterID, float newValue)
{
    if (parameterID == "lowLatency")
    {
        const bool wantLow = newValue >= 0.5f;
        activeLowLatency.store (wantLow, std::memory_order_relaxed);
        triggerAsyncUpdate();
        return;
    }

    if (suppressingScaleSync.load (std::memory_order_acquire))
        return;

    if (parameterID == "key" || parameterID == "scale")
    {
        applyKeyAndScaleToNotes();
    }
    else if (parameterID.startsWith ("note_"))
    {
        if (auto* scaleParam = apvts.getParameter ("scale"))
        {
            suppressingScaleSync.store (true, std::memory_order_release);
            scaleParam->setValueNotifyingHost (scaleParam->convertTo0to1 ((float) ScaleType::Custom));
            suppressingScaleSync.store (false, std::memory_order_release);
        }
    }
}

void PitchCorrectionPlugin::applyKeyAndScaleToNotes()
{
    const int root = juce::jlimit (0, 11, juce::roundToInt (pKey->load()));
    const auto scale = (ScaleType) juce::jlimit (0, (int) ScaleType::Custom, juce::roundToInt (pScale->load()));
    if (scale == ScaleType::Custom)
        return;

    const auto enabled = notesForScale (root, scale);
    suppressingScaleSync.store (true, std::memory_order_release);
    for (int i = 0; i < 12; ++i)
    {
        if (auto* param = apvts.getParameter ("note_" + juce::String (i)))
            param->setValueNotifyingHost (enabled[(size_t) i] ? 1.0f : 0.0f);
    }
    suppressingScaleSync.store (false, std::memory_order_release);
}

void PitchCorrectionPlugin::handleAsyncUpdate()
{
    const bool low = activeLowLatency.load (std::memory_order_relaxed);
    setLatencySamples (low ? correctorLowLat.getLatencySamples() : correctorFullRange.getLatencySamples());
    updateHostDisplay (ChangeDetails().withLatencyChanged (true));
}

void PitchCorrectionPlugin::prepareToPlay (double sampleRate, int)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    correctorLowLat.prepare (currentSampleRate, true);
    correctorFullRange.prepare (currentSampleRate, false);

    const bool low = pLowLatency->load() >= 0.5f;
    activeLowLatency.store (low, std::memory_order_relaxed);
    lastProcessedLowLat = low;
    setLatencySamples (low ? correctorLowLat.getLatencySamples() : correctorFullRange.getLatencySamples());
}

void PitchCorrectionPlugin::releaseResources()
{
    reset();
}

void PitchCorrectionPlugin::reset()
{
    correctorLowLat.reset();
    correctorFullRange.reset();
}

bool PitchCorrectionPlugin::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in  = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    return (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono())
        && (out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono())
        && in == out;
}

void PitchCorrectionPlugin::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0 || buffer.getNumChannels() <= 0)
        return;

    const bool low = pLowLatency->load() >= 0.5f;
    activeLowLatency.store (low, std::memory_order_relaxed);
    auto& corrector = low ? correctorLowLat : correctorFullRange;
    if (low != lastProcessedLowLat)
    {
        corrector.reset();
        lastProcessedLowLat = low;
    }

    PitchCorrectionSettings s;
    s.rootKeyC0 = juce::jlimit (0, 11, juce::roundToInt (pKey->load()));
    for (int i = 0; i < 12; ++i)
        s.noteMask[(size_t) i] = (pNotes[(size_t) i]->load() >= 0.5f) ? 1 : -1;
    s.retuneSpeedMs = pRetune->load();
    s.amount = pAmount->load() * 0.01f;
    s.humanize = pHumanize->load() * 0.01f;
    s.formantPreserve = pFormantPreserve->load() >= 0.5f;
    s.formantShiftSemitones = pFormantShift->load();
    s.transposeSemitones = pTranspose->load();
    s.vibratoDepth = pVibDepth->load() * 0.01f;
    s.vibratoRateHz = pVibRate->load();
    s.robotMode = pRobot->load() >= 0.5f;
    s.concertAHz = pRefHz->load();
    s.mix = pMix->load() * 0.01f;

    float* L = buffer.getWritePointer (0);
    float* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : L;
    corrector.process (L, R, numSamples, s);
}

juce::AudioProcessorEditor* PitchCorrectionPlugin::createEditor()
{
    return new PitchCorrectionEditor (*this);
}

void PitchCorrectionPlugin::setCurrentProgram (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) std::size (kPresets)))
        return;

    currentProgram = index;
    const auto& p = kPresets[(size_t) index];
    auto setVal = [this] (const juce::String& id, float v)
    {
        if (auto* param = apvts.getParameter (id))
            param->setValueNotifyingHost (param->convertTo0to1 (v));
    };

    setVal ("scale", (float) p.scale);
    setVal ("retuneSpeed", p.retuneMs);
    setVal ("amount", p.amount * 100.0f);
    setVal ("humanize", p.humanize * 100.0f);
    setVal ("formantPreserve", p.formantPreserve ? 1.0f : 0.0f);
    setVal ("formantShift", p.formantShift);
    setVal ("transpose", p.transpose);
    setVal ("vibratoDepth", p.vibDepth * 100.0f);
    setVal ("vibratoRate", p.vibRate);
    setVal ("robotMode", p.robot ? 1.0f : 0.0f);
}

const juce::String PitchCorrectionPlugin::getProgramName (int index)
{
    return juce::isPositiveAndBelow (index, (int) std::size (kPresets))
        ? juce::String (kPresets[(size_t) index].name)
        : juce::String();
}

void PitchCorrectionPlugin::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void PitchCorrectionPlugin::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
            const bool low = pLowLatency->load() >= 0.5f;
            activeLowLatency.store (low, std::memory_order_relaxed);
            setLatencySamples (low ? correctorLowLat.getLatencySamples() : correctorFullRange.getLatencySamples());
        }
}

//==============================================================================
// VoiceChangerPlugin

juce::PluginDescription VoiceChangerPlugin::description()
{
    juce::PluginDescription d;
    d.name = "Voice Changer";
    d.descriptiveName = "Radio, megaphone, telephone, intercom, and lo-fi voice changer";
    d.pluginFormatName = kBuiltInFormatName;
    d.category = "Distortion";
    d.manufacturerName = "OpenMix";
    d.version = JUCE_APPLICATION_VERSION_STRING;
    d.fileOrIdentifier = kVoiceChangerId;
    d.uniqueId = 0x4f4d5856;
    d.deprecatedUid = d.uniqueId;
    d.isInstrument = false;
    d.numInputChannels = 2;
    d.numOutputChannels = 2;
    d.hasSharedContainer = false;
    return d;
}

juce::AudioProcessorValueTreeState::ParameterLayout VoiceChangerPlugin::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    juce::StringArray modes;
    for (const auto* m : kVoiceChangerModeNames)
        modes.add (m);

    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID ("mode", 1), "Mode", modes, 0));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("drive", 1), "Drive", juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 45.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("tone", 1), "Tone", juce::NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 0.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("bandwidth", 1), "Bandwidth", juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 55.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("grit", 1), "Grit", juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 15.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("noise", 1), "Static", juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 10.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("mix", 1), "Mix", juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 100.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("outputDb", 1), "Output", juce::NormalisableRange<float> (-24.0f, 12.0f, 0.1f), 0.0f));

    return { params.begin(), params.end() };
}

VoiceChangerPlugin::VoiceChangerPlugin()
    : AudioPluginInstance (BusesProperties()
                               .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                               .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "VoiceChangerState", createParameterLayout())
{
    pMode      = apvts.getRawParameterValue ("mode");
    pDrive     = apvts.getRawParameterValue ("drive");
    pTone      = apvts.getRawParameterValue ("tone");
    pBandwidth = apvts.getRawParameterValue ("bandwidth");
    pGrit      = apvts.getRawParameterValue ("grit");
    pNoise     = apvts.getRawParameterValue ("noise");
    pMix       = apvts.getRawParameterValue ("mix");
    pOutputDb  = apvts.getRawParameterValue ("outputDb");
    changer.prepare (48000.0);
    setLatencySamples (0);
}

void VoiceChangerPlugin::prepareToPlay (double sampleRate, int)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    changer.prepare (currentSampleRate);
    setLatencySamples (0);
}

void VoiceChangerPlugin::releaseResources()
{
    changer.reset();
}

void VoiceChangerPlugin::reset()
{
    changer.reset();
}

bool VoiceChangerPlugin::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in  = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    return (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono())
        && (out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono())
        && in == out;
}

void VoiceChangerPlugin::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0 || buffer.getNumChannels() <= 0)
        return;

    VoiceChangerSettings s;
    s.mode      = juce::jlimit (0, kNumVoiceChangerModes - 1, juce::roundToInt (pMode->load()));
    s.drive     = pDrive->load() * 0.01f;
    s.tone      = pTone->load() * 0.01f;
    s.bandwidth = pBandwidth->load() * 0.01f;
    s.grit      = pGrit->load() * 0.01f;
    s.noise     = pNoise->load() * 0.01f;
    s.mix       = pMix->load() * 0.01f;
    s.outputDb  = pOutputDb->load();

    float* L = buffer.getWritePointer (0);
    float* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : L;
    changer.process (L, R, numSamples, s);
}

juce::AudioProcessorEditor* VoiceChangerPlugin::createEditor()
{
    return new VoiceChangerEditor (*this);
}

void VoiceChangerPlugin::setCurrentProgram (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) std::size (kVoiceChangerPresets)))
        return;
    currentProgram = index;
    const auto& p = kVoiceChangerPresets[(size_t) index];
    auto setVal = [this] (const juce::String& id, float v)
    {
        if (auto* param = apvts.getParameter (id))
            param->setValueNotifyingHost (param->convertTo0to1 (v));
    };
    setVal ("mode",      (float) p.mode);
    setVal ("drive",     p.drive * 100.0f);
    setVal ("tone",      p.tone * 100.0f);
    setVal ("bandwidth", p.band * 100.0f);
    setVal ("grit",      p.grit * 100.0f);
    setVal ("noise",     p.noise * 100.0f);
    setVal ("mix",       p.mix * 100.0f);
    setVal ("outputDb",  p.outputDb);
}

const juce::String VoiceChangerPlugin::getProgramName (int index)
{
    return juce::isPositiveAndBelow (index, (int) std::size (kVoiceChangerPresets))
        ? juce::String (kVoiceChangerPresets[(size_t) index].name)
        : juce::String();
}

void VoiceChangerPlugin::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void VoiceChangerPlugin::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

//==============================================================================
// Analog Saturation

juce::PluginDescription SaturationPlugin::description()
{
    juce::PluginDescription d;
    d.name = "Analog Saturation";
    d.descriptiveName = "Tube, tape and console colour with drive, tone and parallel mix";
    d.pluginFormatName = kBuiltInFormatName;
    d.category = "Distortion";
    d.manufacturerName = "OpenMix";
    d.version = JUCE_APPLICATION_VERSION_STRING;
    d.fileOrIdentifier = kSaturationId;
    d.uniqueId = 0x4f4d5853;
    d.deprecatedUid = d.uniqueId;
    d.isInstrument = false;
    d.numInputChannels = 2;
    d.numOutputChannels = 2;
    d.hasSharedContainer = false;
    return d;
}

juce::AudioProcessorValueTreeState::ParameterLayout SaturationPlugin::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID ("mode", 1), "Style",
                                                            juce::StringArray { "Tube", "Tape", "Console" }, 0));
    auto add = [&] (const char* id, const char* name, float lo, float hi, float value)
    {
        layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID (id, 1), name,
                     juce::NormalisableRange<float> (lo, hi, 0.1f), value));
    };
    add ("drive", "Drive", 0, 24, 6);
    add ("tone", "Tone", -100, 100, 0);
    add ("mix", "Mix", 0, 100, 65);
    add ("outputDb", "Output", -24, 12, 0);
    return layout;
}

SaturationPlugin::SaturationPlugin()
    : AudioPluginInstance (BusesProperties()
                               .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                               .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "SaturationState", createParameterLayout())
{
    mode = apvts.getRawParameterValue ("mode");
    drive = apvts.getRawParameterValue ("drive");
    tone = apvts.getRawParameterValue ("tone");
    mix = apvts.getRawParameterValue ("mix");
    output = apvts.getRawParameterValue ("outputDb");
}

void SaturationPlugin::prepareToPlay (double sr, int) { processor.prepare (sr); }
void SaturationPlugin::releaseResources() { reset(); }
void SaturationPlugin::reset() { processor.reset(); }
bool SaturationPlugin::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet();
    return in == layouts.getMainOutputChannelSet() && (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
}
void SaturationPlugin::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    if (buffer.getNumChannels() == 0) return;
    processor.process (buffer.getWritePointer (0), buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr,
                       buffer.getNumSamples(), juce::roundToInt (mode->load()), drive->load(), tone->load(),
                       mix->load(), output->load());
}
juce::AudioProcessorEditor* SaturationPlugin::createEditor() { return new SaturationEditor (*this); }

void SaturationPlugin::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void SaturationPlugin::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

// DelayPlugin (Studio Echo)

juce::PluginDescription DelayPlugin::description()
{
    juce::PluginDescription d;
    d.name = "Studio Echo";
    d.descriptiveName = "Stereo / ping-pong tape echo with BPM sync, feedback filters and vocal ducking";
    d.pluginFormatName = kBuiltInFormatName;
    d.category = "Delay";
    d.manufacturerName = "OpenMix";
    d.version = JUCE_APPLICATION_VERSION_STRING;
    d.fileOrIdentifier = kDelayId;
    d.uniqueId = 0x4f4d5844;
    d.deprecatedUid = d.uniqueId;
    d.isInstrument = false;
    d.numInputChannels = 2;
    d.numOutputChannels = 2;
    d.hasSharedContainer = false;
    return d;
}

juce::AudioProcessorValueTreeState::ParameterLayout DelayPlugin::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("timeMs", 1), "Time",
        juce::NormalisableRange<float> (10.0f, 2000.0f, 1.0f, 0.45f), 320.0f));
    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID ("bpmSync", 1), "BPM Sync", false));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("bpm", 1), "BPM",
        juce::NormalisableRange<float> (40.0f, 240.0f, 0.5f), 120.0f));
    juce::StringArray divs;
    for (int i = 0; i < 6; ++i)
        divs.add (kDelayDivisionNames[i]);
    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID ("division", 1), "Division", divs, 3));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("feedback", 1), "Feedback",
        juce::NormalisableRange<float> (0.0f, 95.0f, 0.5f), 38.0f));
    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID ("pingPong", 1), "Ping-Pong", false));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("hpfHz", 1), "HPF",
        juce::NormalisableRange<float> (20.0f, 1000.0f, 1.0f, 0.4f), 180.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("lpfHz", 1), "LPF",
        juce::NormalisableRange<float> (800.0f, 20000.0f, 10.0f, 0.4f), 5200.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("duck", 1), "Duck",
        juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 0.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("mix", 1), "Mix",
        juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 28.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("outputDb", 1), "Output",
        juce::NormalisableRange<float> (-24.0f, 12.0f, 0.1f), 0.0f));
    return { params.begin(), params.end() };
}

DelayPlugin::DelayPlugin()
    : AudioPluginInstance (BusesProperties()
                               .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                               .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "DelayState", createParameterLayout())
{
    pTimeMs   = apvts.getRawParameterValue ("timeMs");
    pBpmSync  = apvts.getRawParameterValue ("bpmSync");
    pBpm      = apvts.getRawParameterValue ("bpm");
    pDivision = apvts.getRawParameterValue ("division");
    pFeedback = apvts.getRawParameterValue ("feedback");
    pPingPong = apvts.getRawParameterValue ("pingPong");
    pHpfHz    = apvts.getRawParameterValue ("hpfHz");
    pLpfHz    = apvts.getRawParameterValue ("lpfHz");
    pDuck     = apvts.getRawParameterValue ("duck");
    pMix      = apvts.getRawParameterValue ("mix");
    pOutputDb = apvts.getRawParameterValue ("outputDb");
    delay.prepare (48000.0);
    setLatencySamples (0);
}

void DelayPlugin::prepareToPlay (double sampleRate, int)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    delay.prepare (currentSampleRate);
    setLatencySamples (0);
}

void DelayPlugin::releaseResources() { delay.reset(); }
void DelayPlugin::reset()            { delay.reset(); }

bool DelayPlugin::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in  = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    return (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono())
        && (out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono())
        && in == out;
}

void DelayPlugin::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    if (n <= 0 || buffer.getNumChannels() <= 0)
        return;

    DelaySettings s;
    s.timeMs   = pTimeMs->load();
    s.bpmSync  = pBpmSync->load() >= 0.5f;
    s.bpm      = pBpm->load();
    s.division = juce::jlimit (0, 5, juce::roundToInt (pDivision->load()));
    s.feedback = pFeedback->load() * 0.01f;
    s.pingPong = pPingPong->load() >= 0.5f;
    s.hpfHz    = pHpfHz->load();
    s.lpfHz    = pLpfHz->load();
    s.duck     = pDuck->load() * 0.01f;
    s.mix      = pMix->load() * 0.01f;
    s.outputDb = pOutputDb->load();

    float* L = buffer.getWritePointer (0);
    float* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : L;
    delay.process (L, R, n, s);
}

juce::AudioProcessorEditor* DelayPlugin::createEditor() { return new DelayEditor (*this); }

void DelayPlugin::setCurrentProgram (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) std::size (kDelayPresets)))
        return;
    currentProgram = index;
    const auto& p = kDelayPresets[(size_t) index];
    auto setVal = [this] (const juce::String& id, float v)
    {
        if (auto* param = apvts.getParameter (id))
            param->setValueNotifyingHost (param->convertTo0to1 (v));
    };
    setVal ("timeMs",   p.timeMs);
    setVal ("bpmSync",  p.bpmSync ? 1.0f : 0.0f);
    setVal ("bpm",      p.bpm);
    setVal ("division", (float) p.div);
    setVal ("feedback", p.feedback);
    setVal ("pingPong", p.pingPong ? 1.0f : 0.0f);
    setVal ("hpfHz",    p.hpfHz);
    setVal ("lpfHz",    p.lpfHz);
    setVal ("duck",     p.duck);
    setVal ("mix",      p.mix);
    setVal ("outputDb", p.outputDb);
}

const juce::String DelayPlugin::getProgramName (int index)
{
    return juce::isPositiveAndBelow (index, (int) std::size (kDelayPresets))
        ? juce::String (kDelayPresets[(size_t) index].name) : juce::String();
}

void DelayPlugin::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void DelayPlugin::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

//==============================================================================
// HarmonyPlugin (Vocal Harmony & Doubler)

juce::PluginDescription HarmonyPlugin::description()
{
    juce::PluginDescription d;
    d.name = "Vocal Harmony";
    d.descriptiveName = "Dual-voice scale-aware pitch harmony & modulated Haas stereo vocal doubler";
    d.pluginFormatName = kBuiltInFormatName;
    d.category = "Pitch Shift";
    d.manufacturerName = "OpenMix";
    d.version = JUCE_APPLICATION_VERSION_STRING;
    d.fileOrIdentifier = kVocalHarmonyId;
    d.uniqueId = 0x4f4d5848;
    d.deprecatedUid = d.uniqueId;
    d.isInstrument = false;
    d.numInputChannels = 2;
    d.numOutputChannels = 2;
    d.hasSharedContainer = false;
    return d;
}

juce::AudioProcessorValueTreeState::ParameterLayout HarmonyPlugin::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID ("v1Enabled", 1), "Voice 1", true));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("v1Interval", 1), "Voice 1 Shift", juce::NormalisableRange<float> (-12.0f, 12.0f, 1.0f), 4.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("v1Level", 1), "Voice 1 Level", juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 55.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("v1Pan", 1), "Voice 1 Pan", juce::NormalisableRange<float> (-100.0f, 100.0f, 1.0f), -45.0f));

    params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID ("v2Enabled", 1), "Voice 2", false));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("v2Interval", 1), "Voice 2 Shift", juce::NormalisableRange<float> (-12.0f, 12.0f, 1.0f), 7.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("v2Level", 1), "Voice 2 Level", juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 45.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("v2Pan", 1), "Voice 2 Pan", juce::NormalisableRange<float> (-100.0f, 100.0f, 1.0f), 45.0f));

    params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID ("smartScale", 1), "Scale Snap", true));
    juce::StringArray keys;
    for (int i = 0; i < 12; ++i) keys.add (kNoteNames[i]);
    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID ("key", 1), "Key", keys, 0));
    juce::StringArray scales;
    for (int i = 0; i < 8; ++i) scales.add (kScaleNames[i]);
    params.push_back (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID ("scale", 1), "Scale", scales, 1));
    params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID ("formantPreserve", 1), "Formant", true));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("doublerAmount", 1), "Doubler", juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 45.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("doublerMs", 1), "Spread", juce::NormalisableRange<float> (4.0f, 28.0f, 0.5f), 14.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("dryLevel", 1), "Dry", juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 100.0f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID ("mix", 1), "Mix", juce::NormalisableRange<float> (0.0f, 100.0f, 1.0f), 65.0f));
    return { params.begin(), params.end() };
}

HarmonyPlugin::HarmonyPlugin()
    : AudioPluginInstance (BusesProperties()
                               .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                               .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "HarmonyState", createParameterLayout())
{
    pV1On       = apvts.getRawParameterValue ("v1Enabled");
    pV1St       = apvts.getRawParameterValue ("v1Interval");
    pV1Lvl      = apvts.getRawParameterValue ("v1Level");
    pV1Pan      = apvts.getRawParameterValue ("v1Pan");
    pV2On       = apvts.getRawParameterValue ("v2Enabled");
    pV2St       = apvts.getRawParameterValue ("v2Interval");
    pV2Lvl      = apvts.getRawParameterValue ("v2Level");
    pV2Pan      = apvts.getRawParameterValue ("v2Pan");
    pSmartScale = apvts.getRawParameterValue ("smartScale");
    pKey        = apvts.getRawParameterValue ("key");
    pScale      = apvts.getRawParameterValue ("scale");
    pFormant    = apvts.getRawParameterValue ("formantPreserve");
    pDoublerAmt = apvts.getRawParameterValue ("doublerAmount");
    pDoublerMs  = apvts.getRawParameterValue ("doublerMs");
    pDry        = apvts.getRawParameterValue ("dryLevel");
    pMix        = apvts.getRawParameterValue ("mix");
    harmony.prepare (48000.0);
    setLatencySamples (harmony.getLatencySamples());
}

void HarmonyPlugin::prepareToPlay (double sampleRate, int)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    harmony.prepare (currentSampleRate);
    setLatencySamples (harmony.getLatencySamples());
}

void HarmonyPlugin::releaseResources() { harmony.reset(); }
void HarmonyPlugin::reset()            { harmony.reset(); }

bool HarmonyPlugin::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in  = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    return (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono())
        && (out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono())
        && in == out;
}

void HarmonyPlugin::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    if (n <= 0 || buffer.getNumChannels() <= 0)
        return;

    HarmonySettings s;
    s.v1Enabled       = pV1On->load() >= 0.5f;
    s.v1IntervalSt    = pV1St->load();
    s.v1Level         = pV1Lvl->load() * 0.01f;
    s.v1Pan           = pV1Pan->load() * 0.01f;
    s.v2Enabled       = pV2On->load() >= 0.5f;
    s.v2IntervalSt    = pV2St->load();
    s.v2Level         = pV2Lvl->load() * 0.01f;
    s.v2Pan           = pV2Pan->load() * 0.01f;
    s.smartScale      = pSmartScale->load() >= 0.5f;
    s.rootKeyC0       = juce::jlimit (0, 11, juce::roundToInt (pKey->load()));
    s.scaleIndex      = juce::jlimit (0, 7, juce::roundToInt (pScale->load()));
    s.formantPreserve = pFormant->load() >= 0.5f;
    s.doublerAmount   = pDoublerAmt->load() * 0.01f;
    s.doublerMs       = pDoublerMs->load();
    s.dryLevel        = pDry->load() * 0.01f;
    s.mix             = pMix->load() * 0.01f;

    float* L = buffer.getWritePointer (0);
    float* R = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : L;
    harmony.process (L, R, n, s);
}

juce::AudioProcessorEditor* HarmonyPlugin::createEditor() { return new HarmonyEditor (*this); }

void HarmonyPlugin::setCurrentProgram (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) std::size (kHarmonyPresets)))
        return;
    currentProgram = index;
    const auto& p = kHarmonyPresets[(size_t) index];
    auto setVal = [this] (const juce::String& id, float v)
    {
        if (auto* param = apvts.getParameter (id))
            param->setValueNotifyingHost (param->convertTo0to1 (v));
    };
    setVal ("v1Enabled",       p.v1On ? 1.0f : 0.0f);
    setVal ("v2Enabled",       p.v2On ? 1.0f : 0.0f);
    setVal ("smartScale",      p.smart ? 1.0f : 0.0f);
    setVal ("formantPreserve", p.formant ? 1.0f : 0.0f);
    setVal ("v1Interval",      p.v1St);
    setVal ("v1Level",         p.v1Lvl);
    setVal ("v1Pan",           p.v1Pan);
    setVal ("v2Interval",      p.v2St);
    setVal ("v2Level",         p.v2Lvl);
    setVal ("v2Pan",           p.v2Pan);
    setVal ("doublerAmount",   p.dblAmt);
    setVal ("doublerMs",       p.dblMs);
    setVal ("dryLevel",        p.dry);
    setVal ("mix",             p.mix);
}

const juce::String HarmonyPlugin::getProgramName (int index)
{
    return juce::isPositiveAndBelow (index, (int) std::size (kHarmonyPresets))
        ? juce::String (kHarmonyPresets[(size_t) index].name) : juce::String();
}

void HarmonyPlugin::getStateInformation (juce::MemoryBlock& destData)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, destData);
}

void HarmonyPlugin::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}
}
