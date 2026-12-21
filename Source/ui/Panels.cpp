#include "ui/Panels.h"
#include "ui/ProEqVisual.h"
#include "ui/ProProcessorsVisual.h"
#include "ui/SimpleProcessorsVisual.h"
#include "app/QrCode.h"
#include "ui/Theme.h"
#include "dsp/Biquad.h"
#include "dsp/Dynamics.h"
#include "app/AppSettings.h"
#include "app/Session.h"
#include "app/RemoteServer.h"
#include <juce_cryptography/juce_cryptography.h>

#include <array>
#include <atomic>
#include <cmath>
#include <numbers>

juce::PopupMenu processorVisibilityMenu (bool bus, int mask, std::function<void (int, bool)> setHidden)
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("Hiding controls leaves effects unchanged");
    for (const auto& control : ProcessorVisibility::controls)
    {
        const int bit = bus ? control.bus : control.strip;
        if (bit == 0) continue;
        const bool visible = (mask & bit) == 0;
        menu.addItem (control.name, true, visible, [=] { setHidden (bit, visible); });
    }
    const int bits = bus ? ProcessorVisibility::busControls : ProcessorVisibility::stripControls;
    menu.addSeparator();
    menu.addItem ("Show all controls", [=] { setHidden (bits, false); });
    menu.addItem ("Hide all controls", [=] { setHidden (bits, true); });
    return menu;
}

juce::String processorShortName (Processor p)
{
    switch (p)
    {
        case Processor::Denoise: return "NR";
        case Processor::Gate:    return "Gate";
        case Processor::Eq:      return "EQ";
        case Processor::Comp:    return "Comp";
        case Processor::DeEss:   return "DS";
        case Processor::Duck:    return "Duck";
        case Processor::Reverb:  return "Rev";
        case Processor::Limiter: return "Lim";
    }
    return {};
}

juce::String processorName (Processor p)
{
    switch (p)
    {
        case Processor::Denoise: return "Noise removal";
        case Processor::Gate:    return "Noise gate";
        case Processor::Eq:      return "EQ";
        case Processor::Comp:    return "Compressor";
        case Processor::DeEss:   return "De-esser";
        case Processor::Duck:    return "Ducking";
        case Processor::Reverb:  return "Reverb";
        case Processor::Limiter: return "Limiter";
    }
    return {};
}

std::atomic<bool>& processorOn (ProcessingParams& fx, Processor p)
{
    switch (p)
    {
        case Processor::Denoise: return fx.denoiseOn;
        case Processor::Gate:    return fx.gateOn;
        case Processor::Eq:      return fx.eqOn;
        case Processor::Comp:    return fx.compOn;
        case Processor::DeEss:   return fx.deessOn;
        case Processor::Duck:    return fx.duckOn;
        case Processor::Reverb:  return fx.reverbOn;
        case Processor::Limiter: return fx.limiterOn;
    }
    return fx.gateOn;
}

namespace
{
    // Pinned official archives (DeepFilterNet v0.5.6). Download gets the low-latency one (10 ms
    // instead of 30, which the Denoiser prefers); Install also takes the standard one.
    struct DeepFilterArchive { const char* file; const char* sha256; juce::int64 size; const char* label; omx::Denoiser::Model model; };
    constexpr DeepFilterArchive deepFilterArchives[] {
        { "DeepFilterNet3_ll_onnx.tar.gz", "5998e58e8ba0e09bb76986ef97b84afa065a571ef282d4a1222f341e3251cf3a", 36359660,
          "DeepFilterNet 3 (low latency)", omx::Denoiser::Model::DeepFilterNet },
        { "DeepFilterNet3_onnx.tar.gz", "c94d91f70911001c946e0fabb4aa9adc37045f45a03b56008cb0c8244cb63616", 7983136,
          "DeepFilterNet 3", omx::Denoiser::Model::DeepFilterNet },
    };
    constexpr const DeepFilterArchive& deepFilterArchive = deepFilterArchives[0];   // what Download gets
    std::atomic<bool> deepFilterModelDownloadClaimed { false };

    juce::String deepFilterModelUrl()
    {
        return juce::String ("https://raw.githubusercontent.com/Rikorose/DeepFilterNet/v0.5.6/models/") + deepFilterArchive.file;
    }

    juce::File deepFilterModelsFolder()
    {
        return AppSettings::getLogFolder().getChildFile ("Models");
    }

    const DeepFilterArchive* officialDeepFilterArchive (const juce::File& file)
    {
        for (const auto& archive : deepFilterArchives)
            if (file.existsAsFile() && file.getSize() == archive.size
                && juce::SHA256 (file).toHexString().equalsIgnoreCase (archive.sha256))
                return &archive;
        return nullptr;
    }

    enum class ModelInstallResult { installed, invalidArchive, fileError };

    ModelInstallResult installDeepFilterModelArchive (const juce::File& source)
    {
        const auto folder = deepFilterModelsFolder();
        if (! folder.createDirectory())
            return ModelInstallResult::fileError;

        const auto staging = folder.getChildFile ("DeepFilterNet3.tar.gz.installing");
        staging.deleteFile();
        if (! source.copyFileTo (staging))
            return ModelInstallResult::fileError;

        const auto* archive = officialDeepFilterArchive (staging);
        if (archive == nullptr)
        {
            staging.deleteFile();
            return ModelInstallResult::invalidArchive;
        }

        if (! staging.replaceFileIn (folder.getChildFile (archive->file)))
        {
            staging.deleteFile();
            return ModelInstallResult::fileError;
        }

        return ModelInstallResult::installed;
    }

}

//==============================================================================
// PanelBase

void showSectionPresetMenu (juce::Component& anchor, const juce::String& folder,
                            std::function<std::unique_ptr<juce::XmlElement>()> save,
                            std::function<bool (const juce::XmlElement&)> load)
{
    const auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                         .getChildFile ("OpenMix Presets").getChildFile (folder);
    juce::Component::SafePointer<juce::Component> safe (&anchor);

    juce::PopupMenu menu;
    auto files = dir.findChildFiles (juce::File::findFiles, false, "*.omxsection");
    files.sort();
    for (const auto& f : files)
        menu.addItem (f.getFileNameWithoutExtension(), [safe, f, load]
        {
            if (safe == nullptr)
                return;
            auto xml = juce::parseXML (f);
            if (xml == nullptr || ! load (*xml))
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Preset not loaded",
                                                        f.getFileName() + " isn't a preset for this section.");
        });
    if (files.isEmpty())
        menu.addItem ("No saved presets", false, false, nullptr);

    menu.addSeparator();
    menu.addItem ("Save preset...", [safe, dir, folder, save]
    {
        if (safe == nullptr)
            return;
        auto* w = new juce::AlertWindow ("Save " + folder + " preset", "Saves only these " + folder + " settings under a name.",
                                         juce::MessageBoxIconType::NoIcon, safe.getComponent());
        w->addTextEditor ("name", folder + " preset", "Preset name");
        w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, dir, save, w] (int result)
        {
            const auto name = juce::File::createLegalFileName (w->getTextEditorContents ("name").trim());
            if (safe == nullptr || result != 1 || name.isEmpty())
                return;
            dir.createDirectory();
            const auto file = dir.getChildFile (name + ".omxsection");
            auto write = [file, xml = std::shared_ptr<juce::XmlElement> (save())]
            {
                if (! xml->writeTo (file))
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Preset not saved",
                                                            "Couldn't write " + file.getFullPathName());
            };
            if (! file.existsAsFile())
                return write();
            juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                              .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                              .withTitle ("Replace preset?")
                                              .withMessage ("A preset named \"" + name + "\" already exists. Replace it with these settings?")
                                              .withButton ("Replace", 1)
                                              .withButton ("Cancel", 0)
                                              .withAssociatedComponent (safe.getComponent()),
                                          [write] (int ok) { if (ok != 0) write(); });
        }), true);
    });
    if (! files.isEmpty())
    {
        juce::PopupMenu del;
        for (const auto& f : files)
            del.addItem (f.getFileNameWithoutExtension(), [f]
            {
                if (! f.moveToTrash())
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Preset not deleted",
                                                            "Couldn't move " + f.getFullPathName() + " to the Recycle Bin.");
            });
        menu.addSubMenu ("Delete preset (to Recycle Bin)", del);
    }
    menu.addItem ("Open presets folder", [dir]
    {
        dir.createDirectory();
        dir.startAsProcess();
    });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&anchor).withDeletionCheck (anchor));
}

void enableVoicePadPresets (VoicePadComponent& view, VoicePadParams& pad)
{
    view.onPresets = [&view, &pad] (juce::Component& anchor)   // the view owns the button, so it outlives the menu
    {
        showSectionPresetMenu (anchor, "Voice Pad",
            [&pad] { return Session::saveVoicePadPreset (pad); },
            [&view, &pad] (const juce::XmlElement& xml)
            {
                if (! Session::loadVoicePadPreset (xml, pad))
                    return false;
                view.refreshFromParams();
                return true;
            });
    };
}

PanelBase::PanelBase (const juce::String& t, std::atomic<bool>* flag) : title (t), onFlag (flag)
{
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    setTitle (t);

    if (onFlag != nullptr)
    {
        makeLamp (onButton, "accent");
        onButton.setToggleState (onFlag->load(), juce::dontSendNotification);
        onButton.setTitle (t + " on");
        onButton.onClick = [this]
        {
            onFlag->store (onButton.getToggleState());
            repaintVisual();
            if (onChange) onChange();
        };
        addAndMakeVisible (onButton);
    }

    startTimerHz (30);
}

void PanelBase::addKnob (const KnobSpec& spec)
{
    Knob k;
    k.label = spec.label;
    k.target = &spec.target;
    k.scale = spec.scale;
    k.slider = std::make_unique<DbSlider> (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
    auto* s = k.slider.get();

    s->setRange (spec.min, spec.max, spec.step);
    if (spec.skewMid > 0.0)
        s->setSkewFactorFromMidPoint (spec.skewMid);
    s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 72, 18);
    const auto suffix = spec.suffix;
    s->textFromValueFunction = [suffix] (double v)
    {
        const bool whole = std::abs (v) >= 100.0 || suffix == " %";
        return juce::String (v, whole ? 0 : 1) + suffix;
    };
    if (suffix == " Hz")
    {
        s->valueFromTextFunction = [] (const juce::String& txt)
        {
            const double v = txt.getDoubleValue();
            return txt.containsIgnoreCase ("k") ? v * 1000.0 : v;
        };
    }
    const double span = spec.max - spec.min;
    s->keyStep  = spec.suffix == " dB" ? 1.0 : juce::jmax (spec.step, span / 50.0);
    s->pageStep = spec.suffix == " dB" ? 6.0 : span / 10.0;
    s->homeValue = spec.min <= 0.0 && spec.max >= 0.0 && spec.suffix == " dB" ? 0.0
                 : spec.skewMid > 0.0 ? spec.skewMid : spec.max;
    s->setDoubleClickReturnValue (true, s->homeValue);

    s->setValue (spec.target.load() * spec.scale, juce::dontSendNotification);
    s->updateText();
    s->setTitle (title + " " + spec.label);
    s->setWantsKeyboardFocus (true);
    makeClickable (*s);

    auto* target = &spec.target;
    const double scale = spec.scale;
    s->onValueChange = [this, s, target, scale]
    {
        target->store ((float) (s->getValue() / scale));
        repaintVisual();
        if (onChange) onChange();
    };

    addAndMakeVisible (s);
    knobs.push_back (std::move (k));
}

void PanelBase::syncKnobsFromTargets()
{
    for (auto& k : knobs)
    {
        if (k.target != nullptr && k.slider != nullptr)
        {
            k.slider->setValue (k.target->load() * k.scale, juce::dontSendNotification);
            k.slider->updateText();
        }
    }
}

void PanelBase::setMeter (std::atomic<float>* gainMeter, const juce::String& label)
{
    meterSource = gainMeter;
    meterLabel = label;
}

void PanelBase::setVisual (std::unique_ptr<juce::Component> v, int height)
{
    if (visual != nullptr)
        removeChildComponent (visual.get());
    visual = std::move (v);
    visualHeight = height;
    if (visual != nullptr)
        addAndMakeVisible (*visual);
}

void PanelBase::clearContent()
{
    if (visual != nullptr)
    {
        removeChildComponent (visual.get());
        visual.reset();
    }
    visualHeight = 0;
    for (auto& k : knobs)
        if (k.slider != nullptr)
            removeChildComponent (k.slider.get());
    knobs.clear();
    meterSource = nullptr;
    meterLabel = {};
    meterDb = 0.0f;
    help = {};
}

void PanelBase::enableModeToggle (bool initialSimple, std::function<void (bool)> onToggle)
{
    hasModeToggle = true;
    modeToggleFn = std::move (onToggle);
    makeLamp (modeButton, "key");
    modeButton.setClickingTogglesState (true);
    modeButton.setToggleState (initialSimple, juce::dontSendNotification);
    modeButton.setTitle ("Simple UI mode");
    modeButton.setTooltip ("Switch between classic compact knobs (Simple on) and Pro-series advanced view (off).");
    modeButton.onClick = [this]
    {
        if (modeToggleFn)
            modeToggleFn (modeButton.getToggleState());
    };
    addAndMakeVisible (modeButton);
    resized();
}

void PanelBase::setModeToggleState (bool simple)
{
    if (hasModeToggle)
        modeButton.setToggleState (simple, juce::dontSendNotification);
}

void PanelBase::repaintVisual()
{
    if (visual != nullptr)
        visual->repaint();
}

void PanelBase::timerCallback()
{
    if (meterSource != nullptr)
    {
        const float reduction = -juce::Decibels::gainToDecibels (meterSource->exchange (1.0f), -60.0f);
        meterDb = juce::jmax (reduction, meterDb * 0.85f);
        repaint (meterArea);
    }
    tick();
}

void PanelBase::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();

    g.setColour (t.text);
    g.setFont (Theme::ui (15.0f, true));
    g.drawText (title, titleArea, juce::Justification::centredLeft);

    g.setFont (Theme::ui (11.5f, true).withExtraKerningFactor (0.04f));
    g.setColour (t.textFaint);
    for (const auto& k : knobs)
        g.drawText (k.label.toUpperCase(), k.slider->getBounds().withHeight (16).translated (0, -16),
                    juce::Justification::centred);

    if (meterSource != nullptr)
    {
        auto r = meterArea;
        g.setFont (Theme::ui (11.5f, true));
        g.setColour (t.textFaint);
        g.drawText (meterLabel.toUpperCase(), r.removeFromLeft (110), juce::Justification::centredLeft);

        auto readout = r.removeFromRight (60);
        auto bar = r.toFloat().withSizeKeepingCentre ((float) r.getWidth(), 8.0f);
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (bar, 2.0f);
        g.setColour (t.meterMid);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, meterDb / 24.0f)), 2.0f);

        g.setFont (Theme::mono (12.0f));
        g.setColour (t.textDim);
        g.drawText (meterDb < 0.05f ? juce::String ("0.0 dB") : "-" + juce::String (meterDb, 1) + " dB",
                    readout, juce::Justification::centredRight);
    }

    if (help.isNotEmpty())
    {
        g.setFont (Theme::ui (12.0f));
        g.setColour (t.textDim);
        g.drawFittedText (help, helpArea, juce::Justification::topLeft, 5);   // long help wraps instead of shrinking
    }
}

void PanelBase::resized()
{
    auto r = getLocalBounds().reduced (Theme::s3);

    auto top = r.removeFromTop (30);
    if (onFlag != nullptr)
        onButton.setBounds (top.removeFromRight (64));
    if (hasModeToggle)
    {
        if (onFlag != nullptr)
            top.removeFromRight (6);
        modeButton.setBounds (top.removeFromRight (62));
    }
    titleArea = top;
    r.removeFromTop (Theme::s2);

    if (visual != nullptr && visualHeight > 0)
    {
        visual->setBounds (r.removeFromTop (visualHeight));
        r.removeFromTop (Theme::s2);
    }

    layoutExtra (r);

    if (! knobs.empty())
    {
        r.removeFromTop (16);   // knob labels
        auto row = r.removeFromTop (76);
        const int w = row.getWidth() / (int) knobs.size();
        for (auto& k : knobs)
            k.slider->setBounds (row.removeFromLeft (w).reduced (4, 0));
        r.removeFromTop (Theme::s2);
    }

    meterArea = meterSource != nullptr ? r.removeFromTop (20) : juce::Rectangle<int>();
    if (meterSource != nullptr)
        r.removeFromTop (Theme::s2);
    helpArea = r;
}

//==============================================================================
// ProcessorPanel

ProcessorPanel::ProcessorPanel (MixerEngine& e, ProcessingParams& params, Processor p, int strip)
    : PanelBase (processorName (p), &processorOn (params, p)),
      engine (e), fx (params), kind (p), stripIndex (strip),
      simpleUi (AppSettings::get().simpleProcessorUi()),
      deepFilterModelProgressBar (deepFilterModelProgressValue)
{
    if (p == Processor::Denoise)
    {
        denoiseModel.addItem ("RNNoise", (int) omx::Denoiser::Model::RNNoise + 1);
        denoiseModel.addItem ("DeepFilterNet 3", (int) omx::Denoiser::Model::DeepFilterNet + 1);
        denoiseModel.setSelectedId (juce::jlimit (0, omx::Denoiser::numModels - 1, fx.denoiseModel.load()) + 1, juce::dontSendNotification);
        denoiseModel.setTitle ("Noise removal model");
        denoiseModel.setTooltip ("RNNoise: lightweight, 20 ms. DeepFilterNet 3: highest quality neural noise removal, "
                                 "about 33 ms at 128-sample buffers (40 ms on larger ones) with the low-latency model, "
                                 "20 ms more with the standard one.");
        denoiseModel.onChange = [this]
        {
            fx.denoiseModel.store (denoiseModel.getSelectedId() - 1);
            repaintVisual();
            if (onChange) onChange();
        };
        makeClickable (denoiseModel);
        addAndMakeVisible (denoiseModel);

        // Clean-up runs on its own switches (the panel's On is noise removal only).
        modelLabel.setText ("Model", juce::dontSendNotification);
        cleanupLabel.setText ("Clean-up", juce::dontSendNotification);
        for (auto* l : { &modelLabel, &cleanupLabel })
        {
            l->setFont (Theme::ui (13.0f));
            addAndMakeVisible (l);
        }
        struct CleanupSpec { const char* text; const char* tip; std::atomic<bool>* flag; };
        const CleanupSpec specs[] {
            { "Breaths",  "Turn down breaths between phrases by Breath cut.", &fx.breathOn },
            { "Plosives", "Soften \"p\" and \"b\" pops by ducking only the low end during the burst.", &fx.plosiveOn },
            { "Clicks",   "Remove short mouth clicks and lip smacks above 3 kHz.", &fx.clickOn },
        };
        for (size_t i = 0; i < cleanupToggles.size(); ++i)
        {
            auto& b = cleanupToggles[i];
            auto* flag = specs[i].flag;
            b.setButtonText (specs[i].text);
            makeLamp (b, "key");
            b.setClickingTogglesState (true);
            b.setToggleState (flag->load(), juce::dontSendNotification);
            b.setTitle (juce::String ("Clean-up: ") + specs[i].text);
            b.setTooltip (specs[i].tip);
            b.onClick = [this, &b, flag]
            {
                flag->store (b.getToggleState());
                if (onChange) onChange();
            };
            addAndMakeVisible (b);
        }

        getDeepFilterModelButton.setButtonText ("Download");
        getDeepFilterModelButton.setTooltip ("Download and install the pinned official DeepFilterNet 3 low-latency model.");
        getDeepFilterModelButton.setTitle ("Download DeepFilterNet 3 low-latency model");
        getDeepFilterModelButton.onClick = [this]
        {
            if (deepFilterDownloadActive)
                cancelDeepFilterModelDownload();
            else
                startDeepFilterModelDownload();
        };
        addAndMakeVisible (getDeepFilterModelButton);

        deepFilterModelProgressBar.setPercentageDisplay (true);
        deepFilterModelProgressBar.setTextToDisplay ("Downloading model");
        deepFilterModelProgressBar.setTooltip ("Verifies the pinned model archive before replacing the installed copy.");
        addAndMakeVisible (deepFilterModelProgressBar);
        deepFilterModelProgressBar.setVisible (false);

        installDeepFilterModelButton.setTooltip ("Install a downloaded DeepFilterNet3_ll_onnx.tar.gz (low latency) or DeepFilterNet3_onnx.tar.gz model archive.");
        installDeepFilterModelButton.setTitle ("Install DeepFilterNet 3 model archive");
        installDeepFilterModelButton.onClick = [this]
        {
            deepFilterModelChooser = std::make_unique<juce::FileChooser> (
                "Select the official DeepFilterNet 3 model archive", juce::File(), "*.tar.gz");
            juce::Component::SafePointer<ProcessorPanel> safe (this);
            deepFilterModelChooser->launchAsync (
                juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [safe] (const juce::FileChooser& chooser)
                {
                    if (safe == nullptr || chooser.getResult() == juce::File())
                        return;

                    const auto result = installDeepFilterModelArchive (chooser.getResult());
                    if (result != ModelInstallResult::installed)
                    {
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                            "Model not installed",
                            result == ModelInstallResult::invalidArchive
                                ? "This file doesn't match either pinned official DeepFilterNet 3 model archive."
                                : "OpenMix couldn't copy the model archive into its Models folder.");
                        return;
                    }

                    omx::Denoiser::refreshDeepFilterNetAvailability();
                    safe->repaintVisual();
                    safe->setHelp ("DeepFilterNet 3 model installed. Select it above; it loads on a worker thread.");
                    if (safe->onChange) safe->onChange();
                });
        };
        addAndMakeVisible (installDeepFilterModelButton);
    }
    else if (p == Processor::Duck)
    {
        duckLabel.setText ("Duck under", juce::dontSendNotification);
        duckLabel.setFont (Theme::ui (13.0f));
        addAndMakeVisible (duckLabel);

        duckSource.addItem ("Nothing", 1);
        for (int s = 0; s < kNumStrips; ++s)
        {
            auto& other = engine.getStrip (s);
            if (other.active.load() && s != stripIndex)
                duckSource.addItem (engine.getStripName (s), s + 2);
        }
        duckSource.setSelectedId (fx.duckSource.load() + 2, juce::dontSendNotification);
        if (duckSource.getSelectedId() == 0)
            duckSource.setSelectedId (1, juce::dontSendNotification);
        duckSource.setTitle ("Duck under which strip");
        duckSource.onChange = [this]
        {
            fx.duckSource.store (duckSource.getSelectedId() - 2);
            repaintVisual();
            if (onChange) onChange();
        };
        makeClickable (duckSource);
        addAndMakeVisible (duckSource);
    }

    makeButtonVariant (presetsButton, "subtle");
    presetsButton.setTitle (processorName (p) + " presets");
    presetsButton.setTooltip ("Save these " + processorName (p) + " settings as a preset, or load one.");
    presetsButton.onClick = [this] { showPresets(); };
    addAndMakeVisible (presetsButton);

    enableModeToggle (simpleUi, [this] (bool nextSimple) { setSimpleMode (nextSimple, true); });
    rebuildUi (simpleUi);
}

void ProcessorPanel::showPresets()
{
    showSectionPresetMenu (presetsButton, processorName (kind),
        [this] { return Session::saveProcessorPreset (fx, (int) kind, stripIndex >= 0); },
        [this] (const juce::XmlElement& xml)
        {
            if (! Session::loadProcessorPreset (xml, fx, (int) kind, stripIndex >= 0))
                return false;
            onButton.setToggleState (processorOn (fx, kind).load(), juce::dontSendNotification);
            if (kind == Processor::Denoise)
                denoiseModel.setSelectedId (fx.denoiseModel.load() + 1, juce::dontSendNotification);
            rebuildUi (simpleUi);
            if (onChange) onChange();
            return true;
        });
}

void ProcessorPanel::setSimpleMode (bool simple, bool persistSetting)
{
    if (simple == simpleUi && getVisual() != nullptr)
        return;
    if (persistSetting)
        AppSettings::get().setSimpleProcessorUi (simple);
    setModeToggleState (simple);
    rebuildUi (simple);
}

void ProcessorPanel::initSimpleEqControls (bool hasStripFilters)
{
    if (! simpleEqReady)
    {
        simpleEqReady = true;
        for (int b = 0; b < omx::kEqLegacyBands; ++b)
        {
            auto& key = eqBandKeys[(size_t) b];
            key.setButtonText (omx::eqBandShortName (b));
            makeLamp (key, "key");
            key.setTitle (b == 0 ? "Low shelf" : b == omx::kEqLegacyBands - 1 ? "High band" : "Band " + juce::String (b + 1));
            key.onClick = [this, b] { selectEqBand (b); };
            addChildComponent (key);
        }

        auto setupKnob = [this] (DbSlider& k, juce::Label& label, const juce::String& text)
        {
            k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 72, 18);
            k.setWantsKeyboardFocus (true);
            makeClickable (k);
            addChildComponent (k);
            label.setText (text, juce::dontSendNotification);
            label.setFont (Theme::ui (11.5f, true));
            label.setColour (juce::Label::textColourId, Theme::p().textFaint);
            label.setJustificationType (juce::Justification::centred);
            addChildComponent (label);
        };
        setupKnob (eqGainKnob, eqGainLabel, "GAIN");
        setupKnob (eqFreqKnob, eqFreqLabel, "FREQ");
        setupKnob (eqQKnob, eqQLabel, "Q");

        eqGainKnob.setRange (-omx::kEqMaxDb, omx::kEqMaxDb, 0.1);
        eqGainKnob.getProperties().set ("bipolar", true);
        eqGainKnob.setDoubleClickReturnValue (true, 0.0);
        eqGainKnob.textFromValueFunction = [] (double v) { return (v > 0.05 ? "+" : "") + juce::String (v, 1) + " dB"; };
        eqGainKnob.onValueChange = [this]
        {
            fx.eqUsed[(size_t) eqBand].store (true);
            fx.eqBandOn[(size_t) eqBand].store (true);
            fx.eqDb[(size_t) eqBand].store ((float) eqGainKnob.getValue());
            repaintVisual();
            if (onChange) onChange();
        };

        eqFreqKnob.textFromValueFunction = [] (double v) { return v >= 1000.0 ? juce::String (v / 1000.0, 2) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz"; };
        eqFreqKnob.valueFromTextFunction = [] (const juce::String& s) { const double v = s.getDoubleValue(); return s.containsIgnoreCase ("k") ? v * 1000.0 : v; };
        eqFreqKnob.onValueChange = [this]
        {
            fx.eqUsed[(size_t) eqBand].store (true);
            fx.eqBandOn[(size_t) eqBand].store (true);
            fx.eqHz[(size_t) eqBand].store ((float) eqFreqKnob.getValue());
            repaintVisual();
        };

        eqQKnob.setRange (omx::kEqMinQ, omx::kEqMaxQ, 0.01);
        eqQKnob.setSkewFactorFromMidPoint (1.5);
        eqQKnob.setDoubleClickReturnValue (true, omx::kEqDefaultQ);
        eqQKnob.homeValue = omx::kEqDefaultQ;
        eqQKnob.keyStep = 0.1; eqQKnob.pageStep = 1.0;
        eqQKnob.textFromValueFunction = [] (double v) { return juce::String (v, 2); };
        eqQKnob.onValueChange = [this]
        {
            fx.eqUsed[(size_t) eqBand].store (true);
            fx.eqBandOn[(size_t) eqBand].store (true);
            fx.eqQ[(size_t) eqBand].store ((float) eqQKnob.getValue());
            repaintVisual();
        };

        if (hasStripFilters)
        {
            makeLamp (hpfToggle, "key");
            hpfToggle.setClickingTogglesState (true);
            hpfToggle.setTitle ("High-pass filter");
            hpfToggle.setTooltip ("High-pass filter: cut rumble below the cutoff.");
            hpfToggle.onClick = [this]
            {
                const bool enabled = hpfToggle.getToggleState();
                fx.hpfOn.store (enabled);
                hpfCutoffSlider.setEnabled (enabled);
                hpfCutoffSlider.setAlpha (enabled ? 1.0f : 0.45f);
                repaintVisual();
                if (onChange) onChange();
            };
            addChildComponent (hpfToggle);

            hpfCutoffSlider.setRange (20.0, 1000.0, 1.0);
            hpfCutoffSlider.setSkewFactorFromMidPoint (80.0);
            hpfCutoffSlider.setDoubleClickReturnValue (true, 80.0);
            hpfCutoffSlider.textFromValueFunction = [] (double v) { return juce::String ((int) v) + " Hz"; };
            hpfCutoffSlider.setTitle ("High-pass filter cutoff");
            hpfCutoffSlider.setTooltip ("High-pass filter cutoff. Double-click for 80 Hz.");
            hpfCutoffSlider.setWantsKeyboardFocus (true);
            makeClickable (hpfCutoffSlider);
            hpfCutoffSlider.onValueChange = [this]
            {
                fx.hpfHz.store ((float) hpfCutoffSlider.getValue());
                repaintVisual();
            };
            addChildComponent (hpfCutoffSlider);

            makeLamp (lpfToggle, "key");
            lpfToggle.setClickingTogglesState (true);
            lpfToggle.setTitle ("Low-pass filter");
            lpfToggle.setTooltip ("Low-pass filter: cut hiss above the cutoff.");
            lpfToggle.onClick = [this]
            {
                const bool enabled = lpfToggle.getToggleState();
                fx.lpfOn.store (enabled);
                lpfCutoffSlider.setEnabled (enabled);
                lpfCutoffSlider.setAlpha (enabled ? 1.0f : 0.45f);
                repaintVisual();
                if (onChange) onChange();
            };
            addChildComponent (lpfToggle);

            lpfCutoffSlider.setRange (1000.0, 20000.0, 10.0);
            lpfCutoffSlider.setSkewFactorFromMidPoint (8000.0);
            lpfCutoffSlider.setDoubleClickReturnValue (true, 18000.0);
            lpfCutoffSlider.textFromValueFunction = [] (double v) { return juce::String (v / 1000.0, 1) + " kHz"; };
            lpfCutoffSlider.valueFromTextFunction = [] (const juce::String& s)
            {
                const double v = s.getDoubleValue();
                return (s.containsIgnoreCase ("k") || (v > 0.0 && v < 100.0)) ? v * 1000.0 : v;
            };
            lpfCutoffSlider.setTitle ("Low-pass filter cutoff");
            lpfCutoffSlider.setTooltip ("Low-pass filter cutoff. Double-click for 18 kHz.");
            lpfCutoffSlider.setWantsKeyboardFocus (true);
            makeClickable (lpfCutoffSlider);
            lpfCutoffSlider.onValueChange = [this]
            {
                fx.lpfHz.store ((float) lpfCutoffSlider.getValue());
                repaintVisual();
            };
            addChildComponent (lpfCutoffSlider);
        }
    }
}

void ProcessorPanel::syncSimpleEqWidgets (bool hasStripFilters)
{
    if (! simpleEqReady)
        return;

    const bool showEq = simpleUi && kind == Processor::Eq;
    for (auto& key : eqBandKeys) key.setVisible (showEq);
    const std::array<juce::Component*, 6> eqWidgets {
        &eqGainKnob, &eqFreqKnob, &eqQKnob, &eqGainLabel, &eqFreqLabel, &eqQLabel
    };
    for (auto* c : eqWidgets)
        c->setVisible (showEq);

    if (hasStripFilters)
    {
        hpfToggle.setVisible (showEq);
        hpfCutoffSlider.setVisible (showEq);
        lpfToggle.setVisible (showEq);
        lpfCutoffSlider.setVisible (showEq);
        if (showEq)
        {
            const bool hOn = fx.hpfOn.load(), lOn = fx.lpfOn.load();
            hpfToggle.setToggleState (hOn, juce::dontSendNotification);
            hpfCutoffSlider.setValue (fx.hpfHz.load(), juce::dontSendNotification);
            hpfCutoffSlider.updateText();
            hpfCutoffSlider.setEnabled (hOn);
            hpfCutoffSlider.setAlpha (hOn ? 1.0f : 0.45f);

            lpfToggle.setToggleState (lOn, juce::dontSendNotification);
            lpfCutoffSlider.setValue (fx.lpfHz.load(), juce::dontSendNotification);
            lpfCutoffSlider.updateText();
            lpfCutoffSlider.setEnabled (lOn);
            lpfCutoffSlider.setAlpha (lOn ? 1.0f : 0.45f);
        }
    }

    if (showEq)
        selectEqBand (eqBand);
}

void ProcessorPanel::rebuildUi (bool simple)
{
    simpleUi = simple;
    clearContent();

    const bool onBus = stripIndex < 0;
    auto onVisualEdit = [this] { syncFromVisual(); };
    auto grFn = [this] { return getSmoothedReductionDb(); };

    if (kind == Processor::Eq && simple)
        initSimpleEqControls (! onBus);

    int width = 390;
    int height = 390;

    if (simple)
    {
        switch (kind)
        {
            case Processor::Denoise:
                setVisual (std::make_unique<SimpleDenoiseVisual> (fx, onVisualEdit), 146);
                addKnob ({ "Amount", 0, 100, 1, " %", fx.denoiseAmount, 0.0, 100.0 });
                addKnob ({ "Breath cut", -24, 0, 0.5, " dB", fx.breathDb, 0.0 });
                setMeter (&fx.cleanupGain, "Clean-up");
                setHelp ("RNNoise is lightweight (20 ms). DeepFilterNet 3 gives higher quality with more CPU (about 33-40 ms "
                         "with the low-latency model Download gets). Amount blends processed audio with delayed dry audio. "
                         "Clean-up (no latency) turns down breaths, plosive pops and mouth clicks; Breath cut sets how far breaths drop.");
                height = 532;   // room for three lines of help under the meter
                break;

            case Processor::Gate:
                width = 460;
                setVisual (std::make_unique<SimpleGateVisual> (fx, grFn, onVisualEdit), 156);
                addKnob ({ "Threshold", -80, 0, 0.5, " dB", fx.gateThresholdDb });
                addKnob ({ "Range", -80, 0, 0.5, " dB", fx.gateRangeDb });
                addKnob ({ "Attack", 0.1, 100, 0.1, " ms", fx.gateAttackMs, 1.0 });
                addKnob ({ "Hold", 0, 500, 1, " ms", fx.gateHoldMs, 80.0 });
                addKnob ({ "Release", 10, 1000, 1, " ms", fx.gateReleaseMs, 120.0 });
                setMeter (&fx.gateGain, "Reduction");
                setHelp ("Attack, Hold and Release set how fast the gate opens, how long it stays open and how fast it closes. Range sets how quiet it gets when closed.");
                height = 410;
                break;

            case Processor::Eq:
                width = 560;
                setVisual (std::make_unique<SimpleEqVisual> (engine, fx, ! onBus, onVisualEdit, [this] (int b) { selectEqBand (b); }), 220);
                setHelp ("Eight bands: drag handles on the graph or pick a band key below; scroll over a band to adjust Q.");
                height = onBus ? 466 : 532;
                break;

            case Processor::Comp:
                width = 460;
                setVisual (std::make_unique<SimpleCompVisual> (fx, grFn, onVisualEdit), 156);
                addKnob ({ "Threshold", -60, 0, 0.5, " dB", fx.compThresholdDb });
                addKnob ({ "Ratio", 1, 20, 0.1, ":1", fx.compRatio, 4.0 });
                addKnob ({ "Knee", 0, 18, 0.5, " dB", fx.compKneeDb, 6.0 });
                addKnob ({ "Attack", 0.1, 100, 0.1, " ms", fx.compAttackMs, 5.0 });
                addKnob ({ "Release", 10, 1000, 1, " ms", fx.compReleaseMs, 120.0 });
                setMeter (&fx.compGain, "Reduction");
                setHelp (onBus ? "Attack sets how fast it turns loud parts down and Release how fast it lets go. The safety limiter catches peaks after it."
                               : "Knee softens the point where it starts. Attack sets how fast it turns loud parts down and Release how fast it lets go.");
                height = 410;
                break;

            case Processor::DeEss:
                setVisual (std::make_unique<SimpleDeEssVisual> (engine, fx, grFn, onVisualEdit), 156);
                addKnob ({ "Threshold", -60, 0, 0.5, " dB", fx.deessThresholdDb });
                addKnob ({ "Max cut", 0, 20, 0.5, " dB", fx.deessMaxDb });
                addKnob ({ "Detect Hz", 2500, 12000, 50, " Hz", fx.deessFreqHz, 6500.0 });
                setMeter (&fx.deessGain, "Reduction");
                setHelp ("Frequency picks where harsh S sounds are (2.5 to 12 kHz). Threshold sets when it reacts and Max cut the most it turns them down.");
                height = 410;
                break;

            case Processor::Duck:
                width = 430;
                setVisual (std::make_unique<SimpleDuckVisual> (engine, fx, grFn, onVisualEdit), 156);
                addKnob ({ "Depth", -40, 0, 0.5, " dB", fx.duckDepthDb });
                addKnob ({ "Threshold", -80, 0, 0.5, " dB", fx.duckThresholdDb });
                addKnob ({ "SC HPF", 20, 500, 1, " Hz", fx.duckScHpfHz, 120.0 });
                addKnob ({ "SC LPF", 1000, 20000, 100, " Hz", fx.duckScLpfHz, 6000.0 });
                setMeter (&fx.duckGain, "Ducking");
                setHelp ("Turns this strip down while the trigger strip is louder than Threshold. Use SC HPF/LPF to ignore rumble or hiss in the key.");
                height = 460;
                break;

            case Processor::Reverb:
                width = 450;
                setVisual (std::make_unique<SimpleReverbVisual> (fx, onVisualEdit), 152);
                addKnob ({ "Mix", 0, 100, 1, " %", fx.reverbMix, 0.0, 100.0 });
                addKnob ({ "Room", 0, 100, 1, " %", fx.reverbRoom, 0.0, 100.0 });
                addKnob ({ "Damping", 0, 100, 1, " %", fx.reverbDamp, 0.0, 100.0 });
                addKnob ({ "Pre-delay", 0, 100, 1, " ms", fx.reverbPreDelayMs, 20.0 });
                addKnob ({ "Width", 0, 100, 1, " %", fx.reverbWidth, 0.0, 100.0 });
                setMeter (nullptr, {});
                setHelp ("Adds room sound after the inserts. Pre-delay keeps speech clear of the tail and Damping darkens it.");
                height = 400;
                break;

            case Processor::Limiter:
                width = 410;
                setVisual (std::make_unique<SimpleLimiterVisual> (fx, grFn, onVisualEdit), 156);
                addKnob ({ "Drive", 0, 24, 0.5, " dB", fx.limiterDriveDb });
                addKnob ({ "Ceiling", -24, -0.1, 0.1, " dB", fx.limiterCeilingDb });
                addKnob ({ "Release", 10, 500, 1, " ms", fx.limiterReleaseMs, 100.0 });
                setMeter (&fx.limiterGain, "Reduction");
                setHelp ("Keeps peaks under the ceiling without clipping (adds about 0.15 ms). Drive pushes the level up into it for a louder sound.");
                height = 410;
                break;
        }
    }
    else
    {
        switch (kind)
        {
            case Processor::Denoise:
                width = 580;
                setVisual (std::make_unique<ProDenoiseVisual> (fx, onVisualEdit), 250);
                addKnob ({ "Breath cut", -24, 0, 0.5, " dB", fx.breathDb, 0.0 });
                setMeter (&fx.cleanupGain, "Clean-up");
                setHelp ("RNNoise is lightweight (20 ms); DeepFilterNet 3 gives higher quality (about 33-40 ms with the low-latency model). "
                         "Clean-up (no latency) turns down breaths, plosive pops and mouth clicks.");
                height = 588;   // room for three lines of help under the meter
                break;

            case Processor::Gate:
                width = 660;
                setVisual (std::make_unique<ProGateVisual> (fx, [&fx = fx] { return -juce::Decibels::gainToDecibels (fx.gateGain.exchange (1.0f), -80.0f); }, onVisualEdit), 344);
                setHelp ("Drag T to set when the gate opens and F for how far it closes. The pills set hysteresis, sidechain filter and lookahead.");
                height = 434;
                break;

            case Processor::Eq:
                width = 840;
                setVisual (std::make_unique<ProEqVisual> (engine, fx, ! onBus, onVisualEdit), 442);
                setHelp ("Double-click the graph to add a band, then drag it. Scroll over a band to change its width, Ctrl+drag up or down to make it dynamic, Alt+drag to hear it alone.");
                height = 528;
                break;

            case Processor::Comp:
                width = 700;
                setVisual (std::make_unique<ProCompVisual> (fx, [&fx = fx] { return -juce::Decibels::gainToDecibels (fx.compGain.exchange (1.0f), -60.0f); }, onVisualEdit), 344);
                setHelp ("Drag T (threshold) and R (ratio) on the curve, or pick a style. The pills below set the sidechain filter, lookahead and mix.");
                height = 434;
                break;

            case Processor::DeEss:
                width = 640;
                setVisual (std::make_unique<ProDeEssVisual> (engine, fx, [&fx = fx] { return -juce::Decibels::gainToDecibels (fx.deessGain.exchange (1.0f), -60.0f); }, onVisualEdit), 344);
                setHelp ("Drag the node to pick the harsh frequency and the most it may cut. Audition plays just the sibilance.");
                height = 434;
                break;

            case Processor::Duck:
                width = 700;
                setVisual (std::make_unique<ProDuckVisual> (engine, fx, [&fx = fx] { return -juce::Decibels::gainToDecibels (fx.duckGain.exchange (1.0f), -80.0f); }, onVisualEdit), 324);
                setHelp ("Turns this strip down while the trigger strip is loud. Attack, Hold, Release and sidechain filters shape the trigger.");
                height = 470;
                break;

            case Processor::Reverb:
                width = 660;
                setVisual (std::make_unique<ProReverbVisual> (fx, onVisualEdit), 344);
                setHelp ("Drag R to set room size and mix. Brightness shapes the tail and the low cut keeps it from getting boomy.");
                height = 434;
                break;

            case Processor::Limiter:
                width = 660;
                setVisual (std::make_unique<ProLimiterVisual> (fx, [&fx = fx] { return -juce::Decibels::gainToDecibels (fx.limiterGain.exchange (1.0f), -60.0f); }, onVisualEdit), 344);
                setHelp ("Keeps peaks under the ceiling. 1:1 Audition plays it at the original loudness, so you hear the change, not the level.");
                height = 434;
                break;
        }
    }

    syncSimpleEqWidgets (! onBus);
    if (kind == Processor::Denoise)
        deepFilterModelProgressBar.setVisible (deepFilterDownloadActive);

    setSize (width, height);
    resized();
    repaint();
}

ProcessorPanel::~ProcessorPanel()
{
    deepFilterDownloadGeneration.fetch_add (1, std::memory_order_acq_rel);
    deepFilterDownloadActive = false;
    deepFilterDownloadTask.reset();
    deepFilterDownloadFile.deleteFile();

    if (ownsDeepFilterDownloadSlot)
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
}

void ProcessorPanel::progress (juce::URL::DownloadTask*, juce::int64 bytesDownloaded, juce::int64 totalLength)
{
    deepFilterDownloadBytes.store (bytesDownloaded, std::memory_order_relaxed);
    deepFilterDownloadTotal.store (totalLength, std::memory_order_relaxed);
}

void ProcessorPanel::finished (juce::URL::DownloadTask* task, bool success)
{
    const auto statusCode = task != nullptr ? task->statusCode() : -1;
    const auto file = task != nullptr ? task->getTargetLocation() : juce::File();
    const auto generation = deepFilterDownloadGeneration.load (std::memory_order_acquire);
    juce::Component::SafePointer<ProcessorPanel> safe (this);

    juce::MessageManager::callAsync ([safe, generation, success, statusCode, file]
    {
        if (safe != nullptr)
            safe->finishDeepFilterModelDownload (generation, success, statusCode, file);
    });
}

void ProcessorPanel::startDeepFilterModelDownload()
{
    bool expected = false;
    if (! deepFilterModelDownloadClaimed.compare_exchange_strong (expected, true, std::memory_order_acq_rel))
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
            "Model download already running", "Another Noise removal panel is downloading the model.");
        return;
    }

    ownsDeepFilterDownloadSlot = true;
    const auto folder = deepFilterModelsFolder();
    if (! folder.createDirectory())
    {
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
        ownsDeepFilterDownloadSlot = false;
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
            "Model download failed", "OpenMix couldn't create its Models folder.");
        return;
    }

    deepFilterDownloadFile = folder.getChildFile (juce::String (deepFilterArchive.file) + ".download");
    if (! deepFilterDownloadFile.deleteFile() && deepFilterDownloadFile.existsAsFile())
    {
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
        ownsDeepFilterDownloadSlot = false;
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
            "Model download failed", "OpenMix couldn't clear an incomplete previous download.");
        return;
    }

    const auto generation = deepFilterDownloadGeneration.fetch_add (1, std::memory_order_acq_rel) + 1;
    juce::ignoreUnused (generation);
    deepFilterDownloadBytes.store (0, std::memory_order_relaxed);
    deepFilterDownloadTotal.store (deepFilterArchive.size, std::memory_order_relaxed);
    deepFilterModelProgressValue = 0.0;
    deepFilterLastProgressPercent = -1;
    deepFilterDownloadActive = true;
    deepFilterModelProgressBar.setVisible (true);
    getDeepFilterModelButton.setButtonText ("Cancel");
    getDeepFilterModelButton.setTooltip ("Cancel the model download. The installed model will be kept.");
    getDeepFilterModelButton.setTitle ("Cancel DeepFilterNet 3 model download");
    setHelp ("Downloading the pinned " + juce::String (deepFilterArchive.label)
             + " model. Cancel keeps the currently installed model.");

    const auto options = juce::URL::DownloadTaskOptions().withListener (this);
    deepFilterDownloadTask = juce::URL (deepFilterModelUrl()).downloadToFile (deepFilterDownloadFile, options);
    if (deepFilterDownloadTask == nullptr)
    {
        deepFilterDownloadActive = false;
        deepFilterDownloadFile.deleteFile();
        deepFilterModelProgressBar.setVisible (false);
        getDeepFilterModelButton.setButtonText ("Download");
        getDeepFilterModelButton.setTooltip ("Download and install the pinned official DeepFilterNet 3 low-latency model.");
        getDeepFilterModelButton.setTitle ("Download DeepFilterNet 3 low-latency model");
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
        ownsDeepFilterDownloadSlot = false;
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
            "Model download failed", "OpenMix couldn't start the download. Check your network connection and retry.");
    }
}

void ProcessorPanel::cancelDeepFilterModelDownload()
{
    if (! deepFilterDownloadActive)
        return;

    deepFilterDownloadGeneration.fetch_add (1, std::memory_order_acq_rel);
    deepFilterDownloadActive = false;
    deepFilterDownloadTask.reset();
    deepFilterDownloadFile.deleteFile();
    deepFilterModelProgressValue = 0.0;
    deepFilterModelProgressBar.setVisible (false);
    getDeepFilterModelButton.setButtonText ("Download");
    getDeepFilterModelButton.setTooltip ("Download and install the pinned official DeepFilterNet 3 low-latency model.");
    getDeepFilterModelButton.setTitle ("Download DeepFilterNet 3 low-latency model");
    setHelp ("Model download cancelled. The previous model, if installed, is unchanged.");

    if (ownsDeepFilterDownloadSlot)
    {
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
        ownsDeepFilterDownloadSlot = false;
    }
}

void ProcessorPanel::finishDeepFilterModelDownload (std::uint64_t generation, bool success,
                                                    int statusCode, const juce::File& file)
{
    if (generation != deepFilterDownloadGeneration.load (std::memory_order_acquire))
        return;

    deepFilterDownloadTask.reset();
    deepFilterDownloadActive = false;
    deepFilterModelProgressValue = success && statusCode == 200 ? 1.0 : 0.0;
    deepFilterModelProgressBar.setVisible (false);
    getDeepFilterModelButton.setButtonText ("Download");
    getDeepFilterModelButton.setTooltip ("Download and install the pinned official DeepFilterNet 3 low-latency model.");
    getDeepFilterModelButton.setTitle ("Download DeepFilterNet 3 low-latency model");

    auto result = success && statusCode == 200 && file.getSize() == deepFilterArchive.size
                ? installDeepFilterModelArchive (file)
                : ModelInstallResult::invalidArchive;
    file.deleteFile();

    if (ownsDeepFilterDownloadSlot)
    {
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
        ownsDeepFilterDownloadSlot = false;
    }

    if (result == ModelInstallResult::installed)
    {
        omx::Denoiser::refreshDeepFilterNetAvailability();
        denoiseModel.setSelectedId ((int) deepFilterArchive.model + 1, juce::sendNotification);
        setHelp (juce::String (deepFilterArchive.label) + " is installed and selected. Turn Noise removal on to use it.");
        repaintVisual();
        return;
    }

    const auto message = result == ModelInstallResult::invalidArchive
        ? (statusCode == 200 && success
            ? "The downloaded file didn't match the pinned model checksum. Your previous model is unchanged."
            : "The upstream download failed (HTTP " + juce::String (statusCode) + "). Retry when the network is available.")
        : "OpenMix couldn't install the model. Your previous model is unchanged.";
    setHelp (message);
    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
        "Model download failed", message);
}

void ProcessorPanel::selectEqBand (int band)
{
    eqBand = juce::jlimit (0, omx::kEqLegacyBands - 1, band);
    for (int b = 0; b < omx::kEqLegacyBands; ++b)
        eqBandKeys[(size_t) b].setToggleState (b == eqBand, juce::dontSendNotification);

    eqFreqKnob.setRange (omx::eqMinHz (eqBand), omx::eqMaxHz (eqBand), 1.0);
    eqFreqKnob.setSkewFactorFromMidPoint (std::sqrt ((double) omx::eqMinHz (eqBand) * omx::eqMaxHz (eqBand)));
    eqFreqKnob.setDoubleClickReturnValue (true, omx::kEqDefaultHz[(size_t) eqBand]);
    eqFreqKnob.homeValue = omx::kEqDefaultHz[(size_t) eqBand];
    eqFreqKnob.keyStep = 10.0; eqFreqKnob.pageStep = 100.0;

    const auto sh = (omx::EqShape) std::clamp (fx.eqShape[(size_t) eqBand].load(), 0, (int) omx::EqShape::FlatTilt);
    const bool usesQ = (sh != omx::EqShape::FlatTilt);
    eqQKnob.setEnabled (usesQ);
    eqQKnob.setAlpha (usesQ ? 1.0f : 0.45f);

    const auto name = eqBandKeys[(size_t) eqBand].getTitle();
    eqGainKnob.setTitle (name + " gain");
    eqFreqKnob.setTitle (name + " frequency");
    eqQKnob.setTitle (name + " width (Q)");

    syncEqKnobs();
    if (auto* v = dynamic_cast<SimpleEqVisual*> (getVisual()))
        v->setSelected (eqBand);
}

void ProcessorPanel::syncEqKnobs()
{
    const auto b = (size_t) eqBand;
    eqGainKnob.setValue (fx.eqDb[b].load(), juce::dontSendNotification);
    eqFreqKnob.setValue (fx.eqHz[b].load(), juce::dontSendNotification);
    eqQKnob.setValue (fx.eqQ[b].load(), juce::dontSendNotification);
    for (auto* k : { &eqGainKnob, &eqFreqKnob, &eqQKnob })
        k->updateText();
}

void ProcessorPanel::syncFromVisual()
{
    syncKnobsFromTargets();
    if (kind == Processor::Eq)
    {
        if (simpleUi)
        {
            syncEqKnobs();
            if (stripIndex >= 0)
            {
                hpfCutoffSlider.setValue (fx.hpfHz.load(), juce::dontSendNotification);
                hpfCutoffSlider.updateText();
                lpfCutoffSlider.setValue (fx.lpfHz.load(), juce::dontSendNotification);
                lpfCutoffSlider.updateText();
            }
        }
        else if (auto* eqv = dynamic_cast<ProEqVisual*> (getVisual()))
        {
            eqv->syncFromParams();
        }
    }
    if (onChange)
        onChange();
}

void ProcessorPanel::resized()
{
    PanelBase::resized();
    const auto mode = modeButton.getBounds();   // header row: [title][Presets][Simple][On]
    presetsButton.setBounds (mode.withX (mode.getX() - 6 - 68).withWidth (68));
}

void ProcessorPanel::layoutExtra (juce::Rectangle<int>& r)
{
    if (kind == Processor::Denoise)
    {
        // Two rows on one grid: label column, then 92 px cells (the model menu spans two).
        constexpr int labelW = 72, cellW = 92, gap = 6;
        auto row = r.removeFromTop (28);
        modelLabel.setBounds (row.removeFromLeft (labelW));
        denoiseModel.setBounds (row.removeFromLeft (cellW * 2 + gap));
        row.removeFromLeft (gap);
        getDeepFilterModelButton.setBounds (row.removeFromLeft (cellW));
        row.removeFromLeft (gap);
        installDeepFilterModelButton.setBounds (row.removeFromLeft (cellW));
        r.removeFromTop (Theme::s1);
        auto progressRow = r.removeFromTop (16);
        progressRow.removeFromLeft (labelW);
        deepFilterModelProgressBar.setBounds (progressRow.withWidth (cellW * 4 + gap * 3));
        r.removeFromTop (Theme::s1);
        auto cleanRow = r.removeFromTop (28);
        cleanupLabel.setBounds (cleanRow.removeFromLeft (labelW));
        for (auto& b : cleanupToggles)
        {
            b.setBounds (cleanRow.removeFromLeft (cellW));
            cleanRow.removeFromLeft (gap);
        }
        r.removeFromTop (Theme::s3);
        return;
    }

    if (kind == Processor::Duck)
    {
        auto row = r.removeFromTop (30);
        duckLabel.setBounds (row.removeFromLeft (90));
        duckSource.setBounds (row);
        r.removeFromTop (Theme::s3);
        return;
    }

    if (simpleUi && kind == Processor::Eq)
    {
        auto keys = r.removeFromTop (24);
        const int kw = (keys.getWidth() - (omx::kEqLegacyBands - 1) * 4) / omx::kEqLegacyBands;
        for (auto& key : eqBandKeys)
        {
            key.setBounds (keys.removeFromLeft (kw));
            keys.removeFromLeft (4);
        }
        r.removeFromTop (Theme::s2);
        auto labels = r.removeFromTop (16);
        auto knobsRow = r.removeFromTop (76);
        const int w = knobsRow.getWidth() / 3;
        juce::Label* ls[] { &eqGainLabel, &eqFreqLabel, &eqQLabel };
        DbSlider* ks[] { &eqGainKnob, &eqFreqKnob, &eqQKnob };
        for (int i = 0; i < 3; ++i)
        {
            ls[i]->setBounds (labels.removeFromLeft (w));
            ks[i]->setBounds (knobsRow.removeFromLeft (w).reduced (4, 0));
        }
        r.removeFromTop (Theme::s2);

        if (stripIndex >= 0)
        {
            auto row = r.removeFromTop (28);
            hpfToggle.setBounds (row.removeFromLeft (56));
            row.removeFromLeft (6);
            hpfCutoffSlider.setBounds (row);
            r.removeFromTop (4);
            auto row2 = r.removeFromTop (28);
            lpfToggle.setBounds (row2.removeFromLeft (56));
            row2.removeFromLeft (6);
            lpfCutoffSlider.setBounds (row2);
            r.removeFromTop (Theme::s2);
        }
    }
}

void ProcessorPanel::tick()
{
    if (kind == Processor::Denoise && deepFilterDownloadActive)
    {
        const auto bytes = deepFilterDownloadBytes.load (std::memory_order_relaxed);
        const auto total = deepFilterDownloadTotal.load (std::memory_order_relaxed);
        deepFilterModelProgressValue = total > 0
            ? juce::jlimit (0.0, 1.0, (double) bytes / (double) total) : 0.0;
        deepFilterModelProgressBar.repaint();

        const int percent = juce::roundToInt (deepFilterModelProgressValue * 100.0);
        if (percent != deepFilterLastProgressPercent)
        {
            deepFilterLastProgressPercent = percent;
            setHelp ("Downloading DeepFilterNet 3 model: " + juce::String (percent) + "%. Cancel keeps the currently installed model.");
        }
    }
    else if (kind == Processor::Denoise && fx.denoiseOn.load() && ! fx.denoiseUnavailable.load())
    {
        const auto voice = juce::roundToInt (fx.voiceProbability.load() * 100.0f);
        setHelp ("Removes steady background noise from voice. Adds "
                 + juce::String (fx.denoiseLatencyMs.load()) + " ms latency. Voice detected: "
                 + juce::String (voice) + "%.");
    }

    if (simpleUi)
    {
        if (auto* dv = dynamic_cast<SimpleDenoiseVisual*> (getVisual()))
            dv->pushSample();
        else if (kind != Processor::Eq)
            repaintVisual();
    }
}

//==============================================================================
// SlotMixPanel

SlotMixPanel::SlotMixPanel (const juce::String& pluginName, std::atomic<float>& mix)
    : PanelBase (pluginName + ": wet/dry", nullptr)
{
    addKnob ({ "Mix", 0, 100, 1, " %", mix, 0.0, 100.0 });
    setHelp ("100% is the plugin only. Lower values blend in the dry signal, delayed to match the "
             "plugin's latency (parallel compression, subtle reverb).");
    setSize (300, 210);
}

//==============================================================================
// SendPanel

SendPanel::SendPanel (MixerEngine& e, int stripIndex, int busIndex)
    : PanelBase ("Send to " + e.getBusName (busIndex), &e.getStrip (stripIndex).busOn[busIndex]),
      strip (e.getStrip (stripIndex)), bus (busIndex)
{
    addKnob ({ "Level", -60, 12, 0.1, " dB", strip.sendDb[busIndex], -12.0 });
    addKnob ({ "Pan", -100, 100, 1, " %", strip.sendPan[busIndex], 0.0, 100.0 });

    makeLamp (preButton, "accent");
    preButton.setToggleState (strip.sendPre[busIndex].load(), juce::dontSendNotification);
    preButton.setTitle ("Pre-fader send");
    preButton.onClick = [this]
    {
        strip.sendPre[bus].store (preButton.getToggleState());
        if (onChange) onChange();
    };
    addAndMakeVisible (preButton);

    setHelp ("Pre-fader: this send ignores the strip's fader, so you can give this bus "
             "(for example Discord) its own mix.");
    setSize (300, 230);
}

void SendPanel::layoutExtra (juce::Rectangle<int>& r)
{
    preButton.setBounds (r.removeFromTop (30).withWidth (120));
    r.removeFromTop (Theme::s3);
}

//==============================================================================
// PhoneRemotePanel

struct PhoneRemotePanel::QrCanvas : public juce::Component
{
    omx::QrMatrix qr;

    void paint (juce::Graphics& g) override
    {
        auto box = getLocalBounds().toFloat();
        g.setColour (juce::Colours::white);
        g.fillRoundedRectangle (box, 6.0f);
        g.setColour (Theme::p().line);
        g.drawRoundedRectangle (box.reduced (0.5f), 6.0f, 1.0f);

        if (qr.size <= 0)
            return;

        constexpr int quiet = 3;
        const int total = qr.size + quiet * 2;
        const float cell = juce::jmin (box.getWidth(), box.getHeight()) / (float) total;
        const float ox = box.getCentreX() - 0.5f * cell * (float) total;
        const float oy = box.getCentreY() - 0.5f * cell * (float) total;

        g.setColour (juce::Colours::black);
        for (int y = 0; y < qr.size; ++y)
            for (int x = 0; x < qr.size; ++x)
                if (qr.isDark (x, y))
                    g.fillRect (ox + (float) (x + quiet) * cell, oy + (float) (y + quiet) * cell,
                                std::ceil (cell), std::ceil (cell));
    }
};

PhoneRemotePanel::PhoneRemotePanel (const juce::StringArray& urlsIn, bool running, int port, std::function<void()> onOpenSettings)
    : urls (urlsIn), serverRunning (running), serverPort (port), openSettings (std::move (onOpenSettings))
{
    qrCanvas = std::make_unique<QrCanvas>();
    addAndMakeVisible (*qrCanvas);

    for (int i = 0; i < urls.size(); ++i)
        urlBox.addItem (urls[i], i + 1);
    if (urls.size() > 0)
        urlBox.setSelectedId (1, juce::dontSendNotification);
    urlBox.onChange = [this]
    {
        urlReadout.setText (selectedUrl(), false);
        rebuildQr();
    };
    addChildComponent (urlBox);
    urlBox.setVisible (urls.size() > 1);

    urlReadout.setReadOnly (true);
    urlReadout.setFont (Theme::mono (12.0f));
    urlReadout.setText (selectedUrl(), false);
    addAndMakeVisible (urlReadout);

    makeClickable (copyButton);
    copyButton.onClick = [this]
    {
        const auto u = selectedUrl();
        if (u.isNotEmpty())
        {
            juce::SystemClipboard::copyTextToClipboard (u);
            copyButton.setButtonText ("Copied!");
            juce::Component::SafePointer<PhoneRemotePanel> safe (this);
            juce::Timer::callAfterDelay (1400, [safe]
            {
                if (safe != nullptr)
                    safe->copyButton.setButtonText ("Copy link");
            });
        }
    };
    addAndMakeVisible (copyButton);

    makeClickable (openButton);
    openButton.onClick = [this]
    {
        const auto u = selectedUrl();
        if (u.isNotEmpty())
            juce::URL (u).launchInDefaultBrowser();
    };
    addAndMakeVisible (openButton);

    makeClickable (settingsButton);
    settingsButton.onClick = [this]
    {
        if (openSettings)
            openSettings();
    };
    addChildComponent (settingsButton);
    settingsButton.setVisible (openSettings != nullptr);

    makeClickable (firewallButton);
    firewallButton.setTooltip ("Adds a Windows Firewall rule for Private and Domain networks so phones on trusted Wi-Fi can reach OpenMix. Windows asks for admin.");
    firewallButton.onClick = [this]
    {
        const bool added = RemoteServer::allowThroughFirewall();
        const auto now = RemoteServer::getFirewallStatus();
        const bool ok = now == RemoteServer::FirewallStatus::allowed;
        const bool publicOnly = added && now == RemoteServer::FirewallStatus::noRule;
        firewallButton.setButtonText (ok ? "Firewall allows OpenMix now"
                                    : publicOnly ? "Allowed on Private networks"
                                                 : "Not changed (admin declined?)");
        firewallButton.setEnabled (! ok && ! publicOnly);
        if (ok)
            hintLabel.setText ("Allowed. Reload the page on your phone. Still nothing? Check the phone is on the same network "
                               "(guest Wi-Fi and VPNs block it).", juce::dontSendNotification);
        else if (publicOnly)
            hintLabel.setText ("Allowed on Private and Domain networks. This network is set to Public — switch it to Private "
                               "in Windows Settings so phones can connect.", juce::dontSendNotification);
    };
    addChildComponent (firewallButton);
    // Only offer it when Windows Firewall would actually stop a phone (unknown: offer it anyway).
    const auto fw = serverRunning ? RemoteServer::getFirewallStatus() : RemoteServer::FirewallStatus::allowed;
    firewallButton.setVisible (fw != RemoteServer::FirewallStatus::allowed);
    if (fw == RemoteServer::FirewallStatus::blocked)
        firewallButton.setButtonText ("Windows Firewall blocks phones: Allow OpenMix");
    else if (fw == RemoteServer::FirewallStatus::noRule)
        firewallButton.setButtonText ("Phones can't connect yet: Allow through firewall");

    hintLabel.setFont (Theme::ui (11.5f));
    hintLabel.setColour (juce::Label::textColourId, serverRunning ? Theme::p().textDim : Theme::p().mute);
    hintLabel.setText (serverRunning
        ? "Scan with your phone camera (same Wi-Fi / LAN) or open the link below."
        : ("Server is not listening on TCP port " + juce::String (serverPort) + ". Enable Phone remote in Settings."),
        juce::dontSendNotification);
    addAndMakeVisible (hintLabel);

    rebuildQr();
    setSize (310, 316 + (urls.size() > 1 ? 30 : 0) + (openSettings != nullptr ? 30 : 0) + (firewallButton.isVisible() ? 30 : 0));
}

juce::String PhoneRemotePanel::selectedUrl() const
{
    if (urls.isEmpty())
        return "http://localhost:" + juce::String (serverPort) + "/";
    const int idx = juce::jlimit (0, urls.size() - 1, urlBox.getSelectedId() - 1);
    return urls[idx];
}

void PhoneRemotePanel::rebuildQr()
{
    qrCanvas->qr = omx::encodeQr (selectedUrl().toStdString());
    qrCanvas->repaint();
}

void PhoneRemotePanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.panel);
    g.setFont (Theme::ui (14.0f, true));
    g.setColour (t.text);
    g.drawText ("Phone & browser remote", getLocalBounds().reduced (12, 10).removeFromTop (20), juce::Justification::centredLeft);
}

void PhoneRemotePanel::resized()
{
    auto r = getLocalBounds().reduced (12);
    r.removeFromTop (24);
    hintLabel.setBounds (r.removeFromTop (32));
    r.removeFromTop (6);

    qrCanvas->setBounds (r.removeFromTop (168).withSizeKeepingCentre (168, 168));
    r.removeFromTop (8);

    if (urlBox.isVisible())
    {
        urlBox.setBounds (r.removeFromTop (24));
        r.removeFromTop (6);
    }

    urlReadout.setBounds (r.removeFromTop (24));
    r.removeFromTop (8);

    auto row = r.removeFromTop (26);
    const int bw = (row.getWidth() - 8) / 2;
    copyButton.setBounds (row.removeFromLeft (bw));
    row.removeFromLeft (8);
    openButton.setBounds (row);

    if (firewallButton.isVisible())
    {
        r.removeFromTop (6);
        firewallButton.setBounds (r.removeFromTop (24));
    }

    if (settingsButton.isVisible())
    {
        r.removeFromTop (6);
        settingsButton.setBounds (r.removeFromTop (24));
    }
}

//==============================================================================
// StripHistoryPanel

StripHistoryPanel::StripHistoryPanel (ChannelStrip& s, const juce::String& stripName)
    : strip (s), name (stripName)
{
    setTitle (stripName + " level history");
    setSize (560, 270);
    // Drop whatever piled up before the panel opened, so the first point is current.
    strip.history.inPeak.exchange (0.0f);
    strip.history.outPeak.exchange (0.0f);
    strip.history.gateGain.exchange (1.0f);
    strip.history.compGain.exchange (1.0f);
    startTimerHz (kHz);
}

void StripHistoryPanel::timerCallback()
{
    auto& h = strip.history;
    Point p;
    p.inDb   = juce::Decibels::gainToDecibels (h.inPeak.exchange (0.0f), -90.0f);
    p.outDb  = juce::Decibels::gainToDecibels (h.outPeak.exchange (0.0f), -90.0f);
    p.compDb = -juce::Decibels::gainToDecibels (h.compGain.exchange (1.0f), -60.0f);
    const float gateGain = h.gateGain.exchange (1.0f);
    p.gateOn = strip.fx.gateOn.load();
    p.gateClosed = p.gateOn && gateGain < 0.5f;   // more than 6 dB of gate reduction
    points[(size_t) head] = p;
    head = (head + 1) % kPoints;
    repaint();
}

void StripHistoryPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.panel);

    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (20);
    g.setColour (t.text);
    g.setFont (Theme::ui (13.0f, true));
    g.drawText (name + "  -  last 10 seconds", top, juce::Justification::centredLeft);

    // Legend
    g.setFont (Theme::ui (11.0f));
    struct Key { const char* text; juce::Colour c; };
    const Key keys[] { { "Input", t.textFaint }, { "Output", t.accent }, { "Comp", t.meterHigh }, { "Gate open", t.meterLow } };
    auto lg = top;
    for (int i = (int) std::size (keys) - 1; i >= 0; --i)
    {
        auto k = lg.removeFromRight (juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), keys[i].text) + 18);
        g.setColour (keys[i].c);
        g.fillRect (k.removeFromLeft (10).withSizeKeepingCentre (10, 4));
        g.setColour (t.textDim);
        g.drawText (keys[i].text, k.withTrimmedLeft (4), juce::Justification::centredLeft);
        lg.removeFromRight (6);
    }

    r.removeFromTop (8);
    auto xLabels = r.removeFromBottom (14);
    auto gateLane = r.removeFromBottom (10);
    r.removeFromBottom (4);
    auto axis = r.removeFromLeft (30);
    const auto plot = r.toFloat();

    g.setColour (t.well);
    g.fillRoundedRectangle (plot, 3.0f);

    const float minDb = -60.0f;
    auto yOf = [&] (float db) { return plot.getY() + plot.getHeight() * juce::jlimit (0.0f, 1.0f, db / minDb); };
    auto xOf = [&] (int i) { return plot.getX() + plot.getWidth() * (float) i / (float) (kPoints - 1); };

    g.setFont (Theme::ui (10.0f));
    for (float db : { 0.0f, -12.0f, -24.0f, -36.0f, -48.0f })
    {
        const float y = yOf (db);
        g.setColour (t.line);
        g.drawHorizontalLine ((int) y, plot.getX(), plot.getRight());
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), axis.withY ((int) y - 6).withHeight (12).withTrimmedRight (4),
                    juce::Justification::centredRight);
    }

    juce::Path in, out;
    in.startNewSubPath (plot.getX(), plot.getBottom());
    for (int i = 0; i < kPoints; ++i)
    {
        const auto& p = points[(size_t) ((head + i) % kPoints)];
        const float x = xOf (i);
        in.lineTo (x, yOf (p.inDb));
        if (i == 0) out.startNewSubPath (x, yOf (p.outDb));
        else        out.lineTo (x, yOf (p.outDb));

        // Compressor gain reduction hangs from the top: 24 dB fills 40% of the height.
        if (p.compDb > 0.1f)
        {
            g.setColour (t.meterHigh.withAlpha (0.55f));
            const float w = plot.getWidth() / (float) (kPoints - 1) + 0.5f;
            g.fillRect (x - w * 0.5f, plot.getY(), w, plot.getHeight() * 0.4f * juce::jmin (1.0f, p.compDb / 24.0f));
        }

        if (p.gateOn)
        {
            g.setColour (p.gateClosed ? t.textFaint.withAlpha (0.35f) : t.meterLow);
            const float w = (float) gateLane.getWidth() / (float) (kPoints - 1) + 0.5f;
            g.fillRect ((float) gateLane.getX() + (float) gateLane.getWidth() * (float) i / (float) (kPoints - 1) - w * 0.5f,
                        (float) gateLane.getY(), w, (float) gateLane.getHeight());
        }
    }
    in.lineTo (plot.getRight(), plot.getBottom());
    in.closeSubPath();
    g.setColour (t.textFaint.withAlpha (0.35f));
    g.fillPath (in);
    g.setColour (t.accent);
    g.strokePath (out, juce::PathStrokeType (1.5f));

    g.setColour (t.textFaint);
    g.drawText (strip.fx.gateOn.load() ? "" : "Gate off", gateLane.withX ((int) plot.getX()).withWidth ((int) plot.getWidth()),
                juce::Justification::centred);
    auto xl = xLabels.withX ((int) plot.getX()).withWidth ((int) plot.getWidth());
    g.drawText ("-10 s", xl, juce::Justification::centredLeft);
    g.drawText ("now", xl, juce::Justification::centredRight);
}
