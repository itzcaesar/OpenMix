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
            lowLatButton.setClickingTogglesState (true);
            makeLamp (lowLatButton, "key");
            lowLatButton.setTooltip ("Live low-latency mode (~27 ms @ 48 kHz) vs Full vocal range down to 48 Hz (~43 ms).");
            addAndMakeVisible (lowLatButton);
            lowLatAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "lowLatency", lowLatButton);

            formantButton.setButtonText ("Formant");
            formantButton.setClickingTogglesState (true);
            makeLamp (formantButton, "key");
            formantButton.setTooltip ("Preserve vocal formant envelope during pitch correction.");
            addAndMakeVisible (formantButton);
            formantAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "formantPreserve", formantButton);

            robotButton.setButtonText ("Robot");
            robotButton.setClickingTogglesState (true);
            makeLamp (robotButton, "key");
            robotButton.setTooltip ("Lock vocals onto a single monotone pitch set by Key.");
            addAndMakeVisible (robotButton);
            robotAttach = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, "robotMode", robotButton);

            for (int i = 0; i < 12; ++i)
            {
                auto& k = noteKeys[(size_t) i];
                k.setButtonText (kNoteNames[i]);
                k.setClickingTogglesState (true);
                makeLamp (k, "key");
                addAndMakeVisible (k);
                noteAttaches[(size_t) i] = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (
                    apvts, "note_" + juce::String (i), k);
            }

            addKnob (0, "Retune",   "retuneSpeed",  " ms");
            addKnob (1, "Amount",   "amount",       " %");
            addKnob (2, "Humanize", "humanize",     " %");
            addKnob (3, "Formant",  "formantShift", " st");
            addKnob (4, "Shift",    "transpose",    " st");
            addKnob (5, "Vibrato",  "vibratoDepth", " %");
            addKnob (6, "Vib Rate", "vibratoRate",  " Hz");
            addKnob (7, "A4 Ref",   "refHz",        " Hz");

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
            for (int i = 0; i < 8; ++i)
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

            // 2 rows x 4 knobs
            const int rowH = (r.getHeight() - 8) / 2;
            for (int row = 0; row < 2; ++row)
            {
                auto rowArea = r.removeFromTop (rowH);
                rowArea.removeFromTop (15);
                const int kw = rowArea.getWidth() / 4;
                for (int col = 0; col < 4; ++col)
                {
                    auto cell = rowArea.removeFromLeft (kw).reduced (6, 2);
                    if (auto* k = knobs[(size_t) (row * 4 + col)].get())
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
        std::array<std::unique_ptr<DbSlider>, 8> knobs;
        std::array<juce::String, 8> knobLabels;

        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> keyAttach, scaleAttach;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> lowLatAttach, formantAttach, robotAttach;
        std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 12> noteAttaches;
        std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, 8> knobAttaches;

        juce::Rectangle<int> meterBounds;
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
}

bool BuiltInPluginFormat::fileMightContainThisPluginType (const juce::String& fileOrIdentifier)
{
    return fileOrIdentifier == kPitchCorrectionId;
}

juce::String BuiltInPluginFormat::getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier)
{
    if (fileOrIdentifier == kPitchCorrectionId)
        return "Pitch Correction";
    return {};
}

bool BuiltInPluginFormat::doesPluginStillExist (const juce::PluginDescription& desc)
{
    return desc.fileOrIdentifier == kPitchCorrectionId;
}

void BuiltInPluginFormat::createPluginInstance (const juce::PluginDescription& desc,
                                                double initialSampleRate,
                                                int initialBufferSize,
                                                PluginCreationCallback callback)
{
    if (desc.fileOrIdentifier == kPitchCorrectionId)
    {
        auto plugin = std::make_unique<PitchCorrectionPlugin>();
        plugin->prepareToPlay (initialSampleRate > 0.0 ? initialSampleRate : 48000.0,
                               initialBufferSize > 0 ? initialBufferSize : 512);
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
}
