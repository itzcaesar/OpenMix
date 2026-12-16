#pragma once

#include <JuceHeader.h>
#include "dsp/PitchCorrection.h"
#include "dsp/VoiceChanger.h"
#include "dsp/AnalogSaturation.h"
#include "dsp/CreatorEffects.h"

namespace omx
{
    inline constexpr const char* kBuiltInFormatName = "OpenMix";
    inline constexpr const char* kPitchCorrectionId = "openmix://pitch-correction";
    inline constexpr const char* kVoiceChangerId    = "openmix://voice-changer";
    inline constexpr const char* kSaturationId = "openmix://analog-saturation";
    inline constexpr const char* kDelayId           = "openmix://delay";
    inline constexpr const char* kVocalHarmonyId    = "openmix://vocal-harmony";

    void registerBuiltInPluginFormats (juce::AudioPluginFormatManager& manager);
    juce::Array<juce::PluginDescription> getBuiltInPluginDescriptions();
    bool isBuiltInPluginDescription (const juce::PluginDescription& desc) noexcept;

    class BuiltInPluginFormat final : public juce::AudioPluginFormat
    {
    public:
        BuiltInPluginFormat() = default;
        ~BuiltInPluginFormat() override = default;

        juce::String getName() const override { return kBuiltInFormatName; }
        void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>& results,
                                  const juce::String& fileOrIdentifier) override;
        bool fileMightContainThisPluginType (const juce::String& fileOrIdentifier) override;
        juce::String getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier) override;
        bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
        bool doesPluginStillExist (const juce::PluginDescription&) override;
        bool canScanForPlugins() const override { return false; }
        bool isTrivialToScan() const override { return true; }
        juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
        juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
        bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const noexcept override { return false; }

    protected:
        void createPluginInstance (const juce::PluginDescription&,
                                   double initialSampleRate,
                                   int initialBufferSize,
                                   PluginCreationCallback) override;
    };

    // Real-time Pitch Correction / Autotune insert plugin backed by omx::PitchCorrector.
    class PitchCorrectionPlugin final : public juce::AudioPluginInstance,
                                        private juce::AudioProcessorValueTreeState::Listener,
                                        private juce::AsyncUpdater
    {
    public:
        PitchCorrectionPlugin();
        ~PitchCorrectionPlugin() override;

        static juce::PluginDescription description();

        const juce::String getName() const override { return "Pitch Correction"; }
        void fillInPluginDescription (juce::PluginDescription& desc) const override { desc = description(); }

        void prepareToPlay (double sampleRate, int samplesPerBlock) override;
        void releaseResources() override;
        void reset() override;
        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
        bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }

        int getNumPrograms() override { return 6; }
        int getCurrentProgram() override { return currentProgram; }
        void setCurrentProgram (int index) override;
        const juce::String getProgramName (int index) override;
        void changeProgramName (int, const juce::String&) override {}

        void getStateInformation (juce::MemoryBlock& destData) override;
        void setStateInformation (const void* data, int sizeInBytes) override;

        juce::AudioProcessorValueTreeState& getValueTreeState() noexcept { return apvts; }
        const omx::PitchCorrector& getActiveCorrector() const noexcept
        {
            return activeLowLatency.load (std::memory_order_relaxed) ? correctorLowLat : correctorFullRange;
        }

        // Applies a scale preset directly onto note_0..note_11 parameters (message thread).
        void applyKeyAndScaleToNotes();

    private:
        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
        void parameterChanged (const juce::String& parameterID, float newValue) override;
        void handleAsyncUpdate() override;

        juce::AudioProcessorValueTreeState apvts;

        omx::PitchCorrector correctorLowLat;
        omx::PitchCorrector correctorFullRange;
        double currentSampleRate = 48000.0;
        std::atomic<bool> activeLowLatency { true };
        bool lastProcessedLowLat = true;
        std::atomic<bool> suppressingScaleSync { false };
        int currentProgram = 0;

        // Raw parameter value pointers (audio-thread safe atomic reads)
        std::atomic<float>* pKey = nullptr;
        std::atomic<float>* pScale = nullptr;
        std::array<std::atomic<float>*, 12> pNotes {};
        std::atomic<float>* pRetune = nullptr;
        std::atomic<float>* pAmount = nullptr;
        std::atomic<float>* pHumanize = nullptr;
        std::atomic<float>* pFormantPreserve = nullptr;
        std::atomic<float>* pFormantShift = nullptr;
        std::atomic<float>* pTranspose = nullptr;
        std::atomic<float>* pVibDepth = nullptr;
        std::atomic<float>* pVibRate = nullptr;
        std::atomic<float>* pRobot = nullptr;
        std::atomic<float>* pLowLatency = nullptr;
        std::atomic<float>* pRefHz = nullptr;
        std::atomic<float>* pMix = nullptr;
    };

    // Real-time radio / megaphone / telephone / intercom / lo-fi voice changer plugin.
    class VoiceChangerPlugin final : public juce::AudioPluginInstance
    {
    public:
        VoiceChangerPlugin();
        ~VoiceChangerPlugin() override = default;

        static juce::PluginDescription description();

        const juce::String getName() const override { return "Voice Changer"; }
        void fillInPluginDescription (juce::PluginDescription& desc) const override { desc = description(); }

        void prepareToPlay (double sampleRate, int samplesPerBlock) override;
        void releaseResources() override;
        void reset() override;
        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
        bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }

        int getNumPrograms() override { return 6; }
        int getCurrentProgram() override { return currentProgram; }
        void setCurrentProgram (int index) override;
        const juce::String getProgramName (int index) override;
        void changeProgramName (int, const juce::String&) override {}

        void getStateInformation (juce::MemoryBlock& destData) override;
        void setStateInformation (const void* data, int sizeInBytes) override;

        juce::AudioProcessorValueTreeState& getValueTreeState() noexcept { return apvts; }

    private:
        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

        juce::AudioProcessorValueTreeState apvts;
        omx::VoiceChanger changer;
        double currentSampleRate = 48000.0;
        int currentProgram = 0;

        std::atomic<float>* pMode = nullptr;
        std::atomic<float>* pDrive = nullptr;
        std::atomic<float>* pTone = nullptr;
        std::atomic<float>* pBandwidth = nullptr;
        std::atomic<float>* pGrit = nullptr;
        std::atomic<float>* pNoise = nullptr;
        std::atomic<float>* pMix = nullptr;
        std::atomic<float>* pOutputDb = nullptr;
    };

    class SaturationPlugin final : public juce::AudioPluginInstance
    {
    public:
        SaturationPlugin();
        ~SaturationPlugin() override = default;

        static juce::PluginDescription description();

        const juce::String getName() const override { return "Analog Saturation"; }
        void fillInPluginDescription (juce::PluginDescription& desc) const override { desc = description(); }

        void prepareToPlay (double sampleRate, int samplesPerBlock) override;
        void releaseResources() override;
        void reset() override;
        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
        bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }

        int getNumPrograms() override { return 1; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram (int) override {}
        const juce::String getProgramName (int) override { return "Default"; }
        void changeProgramName (int, const juce::String&) override {}

        void getStateInformation (juce::MemoryBlock& destData) override;
        void setStateInformation (const void* data, int sizeInBytes) override;

        juce::AudioProcessorValueTreeState& getValueTreeState() noexcept { return apvts; }

    private:
        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

        juce::AudioProcessorValueTreeState apvts;
        AnalogSaturation processor;
        std::atomic<float> *mode, *drive, *tone, *mix, *output;
    };

    // Real-time stereo / ping-pong Studio Echo insert plugin.
    class DelayPlugin final : public juce::AudioPluginInstance
    {
    public:
        DelayPlugin();
        ~DelayPlugin() override = default;

        static juce::PluginDescription description();

        const juce::String getName() const override { return "Studio Echo"; }
        void fillInPluginDescription (juce::PluginDescription& desc) const override { desc = description(); }

        void prepareToPlay (double sampleRate, int samplesPerBlock) override;
        void releaseResources() override;
        void reset() override;
        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
        bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        double getTailLengthSeconds() const override { return 2.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }

        int getNumPrograms() override { return 5; }
        int getCurrentProgram() override { return currentProgram; }
        void setCurrentProgram (int index) override;
        const juce::String getProgramName (int index) override;
        void changeProgramName (int, const juce::String&) override {}

        void getStateInformation (juce::MemoryBlock& destData) override;
        void setStateInformation (const void* data, int sizeInBytes) override;

        juce::AudioProcessorValueTreeState& getValueTreeState() noexcept { return apvts; }

    private:
        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

        juce::AudioProcessorValueTreeState apvts;
        omx::DelayEngine delay;
        double currentSampleRate = 48000.0;
        int currentProgram = 0;

        std::atomic<float>* pTimeMs = nullptr;
        std::atomic<float>* pBpmSync = nullptr;
        std::atomic<float>* pBpm = nullptr;
        std::atomic<float>* pDivision = nullptr;
        std::atomic<float>* pFeedback = nullptr;
        std::atomic<float>* pPingPong = nullptr;
        std::atomic<float>* pHpfHz = nullptr;
        std::atomic<float>* pLpfHz = nullptr;
        std::atomic<float>* pDuck = nullptr;
        std::atomic<float>* pMix = nullptr;
        std::atomic<float>* pOutputDb = nullptr;
    };

    // Real-time dual-voice pitch harmony & Haas stereo vocal doubler insert plugin.
    class HarmonyPlugin final : public juce::AudioPluginInstance
    {
    public:
        HarmonyPlugin();
        ~HarmonyPlugin() override = default;

        static juce::PluginDescription description();

        const juce::String getName() const override { return "Vocal Harmony"; }
        void fillInPluginDescription (juce::PluginDescription& desc) const override { desc = description(); }

        void prepareToPlay (double sampleRate, int samplesPerBlock) override;
        void releaseResources() override;
        void reset() override;
        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
        bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override;

        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }

        int getNumPrograms() override { return 5; }
        int getCurrentProgram() override { return currentProgram; }
        void setCurrentProgram (int index) override;
        const juce::String getProgramName (int index) override;
        void changeProgramName (int, const juce::String&) override {}

        void getStateInformation (juce::MemoryBlock& destData) override;
        void setStateInformation (const void* data, int sizeInBytes) override;

        juce::AudioProcessorValueTreeState& getValueTreeState() noexcept { return apvts; }

    private:
        static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

        juce::AudioProcessorValueTreeState apvts;
        omx::HarmonyEngine harmony;
        double currentSampleRate = 48000.0;
        int currentProgram = 0;

        std::atomic<float>* pV1On = nullptr;
        std::atomic<float>* pV1St = nullptr;
        std::atomic<float>* pV1Lvl = nullptr;
        std::atomic<float>* pV1Pan = nullptr;
        std::atomic<float>* pV2On = nullptr;
        std::atomic<float>* pV2St = nullptr;
        std::atomic<float>* pV2Lvl = nullptr;
        std::atomic<float>* pV2Pan = nullptr;
        std::atomic<float>* pSmartScale = nullptr;
        std::atomic<float>* pKey = nullptr;
        std::atomic<float>* pScale = nullptr;
        std::atomic<float>* pFormant = nullptr;
        std::atomic<float>* pDoublerAmt = nullptr;
        std::atomic<float>* pDoublerMs = nullptr;
        std::atomic<float>* pDry = nullptr;
        std::atomic<float>* pMix = nullptr;
    };
}
