#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "ui/Widgets.h"
#include "ui/ProcessorVisibility.h"

#include <cstdint>

// Pop-over panels opened from a strip or bus: one per built-in processor,
// plus wet/dry insert mix and bus send panels.

void resetBuiltIns (juce::Component&, ProcessingParams&, bool bus, int single, std::function<void()> refresh);
void resetVoicePad (juce::Component&, VoicePadParams&, std::function<void()> refresh);
juce::PopupMenu processorVisibilityMenu (bool bus, int mask, std::function<void (int, bool)> setHidden);

juce::String processorShortName (Processor);   // label on the strip key, e.g. "NR"
juce::String processorName (Processor);        // full name, e.g. "Noise removal"
std::atomic<bool>& processorOn (ProcessingParams&, Processor);

// Presets menu for one section (a processor or the voice pad), shown under `anchor`. Presets are
// files in Documents/OpenMix Presets/<folder>; `load` returns false when a file isn't for this section.
void showSectionPresetMenu (juce::Component& anchor, const juce::String& folder,
                            std::function<std::unique_ptr<juce::XmlElement>()> save,
                            std::function<bool (const juce::XmlElement&)> load);
void enableVoicePadPresets (VoicePadComponent&, VoicePadParams&);   // Presets button on a voice pad view

// Base: title, On lamp, optional interactive visual + overview card, optional
// extra controls, rotary knobs, optional meter, and help text.
class PanelBase : public juce::Component, private juce::Timer
{
public:
    std::function<void()> onChange;   // tell the strip/bus to refresh its keys

protected:
    PanelBase (const juce::String& title, std::atomic<bool>* onFlag);

    struct KnobSpec
    {
        juce::String label;
        double min, max, step;
        juce::String suffix;
        std::atomic<float>& target;
        double skewMid = 0.0;      // 0 = linear
        double scale = 1.0;        // shown value = stored * scale (e.g. 0..1 shown as 0..100 %)
    };

    void addKnob (const KnobSpec&);
    void setHelp (const juce::String& text) { help = text; repaint(); }
    void setMeter (std::atomic<float>* gainMeter, const juce::String& meterLabel);
    void setVisual (std::unique_ptr<juce::Component> v, int height);
    void clearContent();
    void enableModeToggle (bool initialSimple, std::function<void (bool simple)> onToggle);
    void setModeToggleState (bool simple);
    juce::Component* getVisual() const noexcept { return visual.get(); }
    void repaintVisual();
    void syncKnobsFromTargets();
    float getSmoothedReductionDb() const noexcept { return meterDb; }

    virtual void layoutExtra (juce::Rectangle<int>&) {}   // extra controls below visual / above knobs
    virtual void tick() {}

    void paint (juce::Graphics&) override;
    void resized() override;

    juce::TextButton onButton { "On" };
    juce::TextButton modeButton { "Simple" };
    juce::String help;

private:
    void timerCallback() override;

    struct Knob
    {
        std::unique_ptr<DbSlider> slider;
        juce::String label;
        std::atomic<float>* target = nullptr;
        double scale = 1.0;
    };

    juce::String title;
    std::atomic<bool>* onFlag;
    bool hasModeToggle = false;
    std::function<void (bool)> modeToggleFn;
    std::unique_ptr<juce::Component> visual;
    int visualHeight = 0;
    std::vector<Knob> knobs;
    std::atomic<float>* meterSource = nullptr;
    juce::String meterLabel;
    float meterDb = 0.0f;
    juce::Rectangle<int> titleArea, helpArea, meterArea;
};

class ProcessorPanel : public PanelBase, private juce::URL::DownloadTaskListener
{
public:
    // stripIndex: the strip these settings belong to, or -1 for a bus.
    ProcessorPanel (MixerEngine&, ProcessingParams&, Processor, int stripIndex = -1);
    ~ProcessorPanel() override;

    bool isSimpleMode() const noexcept { return simpleUi; }
    void setSimpleMode (bool simple, bool persistSetting = true);

private:
    void rebuildUi (bool simple);
    void initSimpleEqControls (bool hasStripFilters);
    void syncSimpleEqWidgets (bool hasStripFilters);
    void selectEqBand (int band);
    void syncEqKnobs();
    void layoutExtra (juce::Rectangle<int>&) override;
    void resized() override;
    void tick() override;
    void syncFromVisual();
    void showPresets();
    void progress (juce::URL::DownloadTask*, juce::int64 bytesDownloaded, juce::int64 totalLength) override;
    void finished (juce::URL::DownloadTask*, bool success) override;
    void startDeepFilterModelDownload();
    void cancelDeepFilterModelDownload();
    void finishDeepFilterModelDownload (std::uint64_t generation, bool success, int statusCode, const juce::File& file);

    MixerEngine& engine;
    ProcessingParams& fx;
    Processor kind;
    int stripIndex;
    bool simpleUi = false;
    bool simpleEqReady = false;
    juce::TextButton presetsButton { "Presets" };
    int eqBand = omx::kEqLegacyMid;
    std::array<juce::TextButton, omx::kEqLegacyBands> eqBandKeys;
    DbSlider eqGainKnob, eqFreqKnob, eqQKnob;
    juce::Label eqGainLabel, eqFreqLabel, eqQLabel;
    juce::TextButton hpfToggle { "HPF" }, lpfToggle { "LPF" };
    DbSlider hpfCutoffSlider { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight },
             lpfCutoffSlider { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    juce::ComboBox duckSource;
    juce::Label duckLabel;
    juce::ComboBox denoiseModel;
    juce::Label modelLabel, cleanupLabel;
    std::array<juce::TextButton, 3> cleanupToggles;   // breaths, plosives, clicks
    juce::TextButton getDeepFilterModelButton { "Get model" }, installDeepFilterModelButton { "Install..." };
    std::unique_ptr<juce::FileChooser> deepFilterModelChooser;
    double deepFilterModelProgressValue = 0.0;
    juce::ProgressBar deepFilterModelProgressBar;
    juce::File deepFilterDownloadFile;
    std::unique_ptr<juce::URL::DownloadTask> deepFilterDownloadTask;
    std::atomic<juce::int64> deepFilterDownloadBytes { 0 }, deepFilterDownloadTotal { 0 };
    std::atomic<std::uint64_t> deepFilterDownloadGeneration { 0 };
    bool deepFilterDownloadActive = false, ownsDeepFilterDownloadSlot = false;
    int deepFilterLastProgressPercent = -1;

};

class SlotMixPanel : public PanelBase
{
public:
    SlotMixPanel (const juce::String& pluginName, std::atomic<float>& mix);
};

class SendPanel : public PanelBase
{
public:
    SendPanel (MixerEngine&, int stripIndex, int busIndex);

private:
    void layoutExtra (juce::Rectangle<int>&) override;

    ChannelStrip& strip;
    int bus;
    juce::TextButton preButton { "Pre-fader" };
};

// Pop-over showing live LAN links + scannable QR code for the phone / browser remote.
class PhoneRemotePanel : public juce::Component
{
public:
    PhoneRemotePanel (const juce::StringArray& urls, bool running, int port, std::function<void()> onOpenSettings = {});

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::String selectedUrl() const;
    void rebuildQr();

    juce::StringArray urls;
    bool serverRunning = false;
    int serverPort = 8080;
    std::function<void()> openSettings;

    juce::ComboBox urlBox;
    juce::TextEditor urlReadout;
    juce::TextButton copyButton { "Copy link" };
    juce::TextButton openButton { "Open in browser" };
    juce::TextButton settingsButton { "Remote settings..." };
    juce::TextButton firewallButton { "Phone can't connect? Allow through firewall" };
    juce::Label hintLabel;

    struct QrCanvas;
    std::unique_ptr<QrCanvas> qrCanvas;
};

// The last 10 s of one strip: input peak (shaded), output peak (line), compressor gain reduction
// hanging from the top, and a lane under the graph showing when the gate held the mic closed.
// Answers "why is my mic cutting out / pumping" at a glance.
class StripHistoryPanel : public juce::Component, private juce::Timer
{
public:
    StripHistoryPanel (ChannelStrip&, const juce::String& stripName);

private:
    struct Point { float inDb = -90.0f, outDb = -90.0f, compDb = 0.0f; bool gateOn = false, gateClosed = false; };
    static constexpr int kHz = 30, kSeconds = 10, kPoints = kHz * kSeconds;

    void timerCallback() override;
    void paint (juce::Graphics&) override;

    ChannelStrip& strip;
    juce::String name;
    std::array<Point, kPoints> points {};
    int head = 0;   // next write = oldest point
};
