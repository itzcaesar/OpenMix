#pragma once

#include <JuceHeader.h>
#include "engine/ChannelStrip.h"
#include <future>
#include "engine/CpuMeter.h"
#include "engine/ExternalIO.h"
#include "engine/DriverBridge.h"
#include "engine/PluginScanner.h"
#include "dsp/Metering.h"
#include "dsp/TruePeak.h"
#include "dsp/Automix.h"
#include "creator/Recorder.h"
#include "creator/Soundboard.h"
#include "creator/MediaPlayer.h"

// Where a bus goes.
enum class BusTarget : int
{
    Off           = 0,
    MainPair      = 1,   // an output pair of the main device
    Device        = 2,   // a separate Windows output device (with drift correction)
    VirtualDriver = 3    // OpenMix shared-memory bridge (OpenMixASIO / future WDM driver)
};

struct Bus
{
    ControlLocks controls;
    std::atomic<bool>  active { false };        // shown and processed
    std::atomic<bool>  monitor { false };       // the bus you listen on: gets soloed strips
    std::atomic<float> faderDb { 0.0f };
    std::atomic<bool>  mute { false };
    std::atomic<int>   target { (int) BusTarget::MainPair };
    std::atomic<int>   outputPair { 0 };        // for BusTarget::MainPair (0 = outs 1/2)
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };
    std::atomic<float> rmsL { 0.0f }, rmsR { 0.0f };   // sustained level, for the RMS meter
    std::atomic<float> limiterGain { 1.0f };   // lowest safety-limiter gain since the UI last read it

    // Loudness normalisation (off by default): a slow gain that pulls this bus
    // towards normTargetLufs (streaming ~-14, broadcast ~-23), clamped to +/-12 dB.
    // normGain is the gain actually applied, for the UI to show.
    std::atomic<bool>  normOn { false };
    std::atomic<float> normTargetLufs { -14.0f };
    std::atomic<float> normGain { 1.0f };

    // True-peak limiter (off by default): after the fader, holds the bus under tpCeilingDb dBTP
    // (streaming platforms ask for -1). The safety limiter after it stays as the last net.
    std::atomic<bool>  tpLimitOn { false };
    std::atomic<float> tpCeilingDb { -1.0f };

    // Bus-to-bus feeds: feedOn[d] sends this bus, after its fader and limiter, into bus d at
    // feedDb[d]. Set feedOn through MixerEngine::setBusFeed, which refuses loops.
    std::array<std::atomic<bool>, kNumBuses> feedOn {};
    std::array<std::atomic<float>, kNumBuses> feedDb {};

    // Bus processing, in order: EQ -> compressor -> VST3 inserts -> VoicePad -> loudness normalisation
    // -> fader -> safety limiter.
    // Only the EQ and compressor fields of `fx` are used on a bus.
    ProcessingParams fx;
    PluginChain inserts;

    // Strip-style Balance / Dual Stereo Pan (default Dual -1/+1 = bit-exact pass-through).
    std::atomic<int>   panMode { ChannelStrip::PanDual };
    std::atomic<int>   panLaw  { ChannelStrip::PanLaw3dB };
    std::atomic<float> panL    { -1.0f };
    std::atomic<float> panR    {  1.0f };

    // Output alignment delay in ms (0..500); DelayLine allocates lazily only when > 0.
    static constexpr float maxAlignDelayMs = 500.0f;
    std::atomic<float> alignDelayMs { 0.0f };

    // Live stereo phase correlation (-1..+1), updated by BusAnalysis on the UI timer.
    std::atomic<float> correlation { 0.0f };

    int processingDelaySamples (double sampleRate) const noexcept
    {
        const int comp = fx.compOn.load() ? std::clamp ((int) std::lround (
            std::clamp (fx.compLookaheadMs.load(), 0.0f, 10.0f) * 0.001 * sampleRate),
            0, omx::Compressor::kMaxLookahead - 1) : 0;
        const int align = (int) std::lround (std::clamp (alignDelayMs.load(), 0.0f, maxAlignDelayMs) * 0.001 * sampleRate);
        return comp + inserts.latencySamples.load() + (tpLimitOn.load() ? omx::TruePeakLimiter::latency : 0) + align;
    }
    VoicePadParams pad;
    std::atomic<bool> padEnabled { true };   // off: the voice pad is bypassed on this bus (and its button hidden)
    bool padWasEnabled = true;               // audio thread

    // Analysis feed for the UI (loudness, spectrum): the audio thread writes, the UI reads.
    juce::AbstractFifo analysisFifo { 32768 };
    juce::AudioBuffer<float> analysisBuffer { 2, 32768 };

    juce::String deviceName;                    // for BusTarget::Device (message thread only)
    std::unique_ptr<DeviceOutputSink> sink;
    juce::CriticalSection sinkLock;
    // Clock ratio the last sink learned, and its device (message thread only): a reopened sink
    // on the same device starts from it instead of dropping out while it relearns.
    double learnedRatio = 1.0;
    juce::String learnedRatioDevice;
    // BusTarget::Device: open it in WASAPI exclusive mode, past Windows' mixer and the device's
    // sound effects (like VoiceMeeter's WDM). Falls back to shared mode if Windows refuses;
    // ignored on virtual cables.
    bool exclusive = false;   // message thread only

    // A virtual (B) bus placed in a free hardware slot once B1-B4 are taken
    // (message thread only). Named B5, B6... and shown after B4. Hardware buses
    // never borrow virtual slots.
    std::atomic<bool> borrowed { false };   // read by remote-control threads for bus names

    // Custom name (message thread only). Empty means the default name
    // (kBusNames[slot]: A1..A4 / B1..B4, or B5.. for a borrowed slot). The bus's group is its slot, never
    // its name -- see MixerEngine::isVirtualBus / omx::isVirtualBusSlot --
    // so renaming a bus can never move it between the Hardware and Virtual
    // groups. Persisted in the session file by Session::save/apply.
    juce::String customName;
    juce::String note;   // free text shown on the name plate's tooltip (message thread)
    int colour = -1;   // -1 = slot default (Theme::busColour), 0..numTapeColours-1 = tapeColours, < -1 = custom ARGB
    int icon   = 0;    // name plate icon (StripIcons), 0 = none
    int viewMask = -1; // BusView's folded / hidden parts, -1 = not set yet (message thread)
    std::atomic<int>   linkGroup { 0 };     // 0 = none, 1..4 = fader link group (DCA), independent of strips
    std::atomic<float> groupDb { 0.0f };    // active DCA group offset / -200 dB when group muted (audio thread)
};

class MixerEngine : private juce::AudioIODeviceCallback
{
public:
    MixerEngine();
    ~MixerEngine() override;

    // Restore a saved device only. Changing driver clears both device selections.
    void start (const juce::XmlElement* savedDeviceState);
    static juce::String selectAudioDriver (juce::AudioDeviceManager&, const juce::String& driver);
    void rememberWorkingAudio();
    // Lazy-allocates a bus alignment DelayLine off the audio thread before enabling delay.
    void setBusAlignDelayMs (int bus, float ms);
    void ensureBusAlignLine (int bus);
    bool canRestoreAudio() const { return previousDriver.isNotEmpty(); }
    juce::String restoreWorkingAudio();

    // ASIO is one device for both directions: JUCE opens its inputs only when the input name matches the output.
    static void pairInputWithOutput (juce::AudioDeviceManager&, juce::AudioDeviceManager::AudioDeviceSetup&);

    juce::AudioDeviceManager& getDeviceManager() noexcept { return deviceManager; }
    juce::AudioPluginFormatManager& getFormatManager() noexcept { return formatManager; }
    PluginScanner& getScanner() noexcept { return *scanner; }
    Recorder& getRecorder() noexcept { return recorder; }
    ReplayBuffer& getReplay() noexcept { return replay; }
    Soundboard& getSoundboard() noexcept { return soundboard; }
    MediaPlayer& getMediaPlayer() noexcept { return mediaPlayer; }

    // Bumped when something outside the UI (phone / WebSocket remote) changes a setting.
    std::atomic<int> externalChanges { 0 };

    // Scenes (message thread only): saved snapshots of the mix, see Session::captureScene.
    struct Scene
    {
        juce::String name;
        std::unique_ptr<juce::XmlElement> state;
        juce::String autoAppExe;   // optional foreground .exe (e.g. "VALORANT-Win64-Shipping.exe") that auto-recalls this scene
        int recall = 15;           // Session::SceneRecall bits: what recalling this scene puts back
        int fadeMs = -1;           // this scene's own fade time; -1 = the default in Settings
    };
    std::vector<Scene> scenes;
    int currentScene = -1;

    // Session notes (the sidebar's Notes; message thread, saved in the session).
    juce::String sessionNotes;

    // Per-app memory (message thread, saved in the session): the last settings of each app
    // strip, by .exe in lower case, so a strip given that app again comes back the same.
    std::map<juce::String, juce::XmlElement> appMemory;

    // Mic check: the message thread arms it for one strip with an empty buffer; the audio
    // thread copies that strip's processed signal in until the buffer is full, then sets
    // strip back to -1. Read the buffer only once `strip` is -1 again.
    struct MicCheck
    {
        std::atomic<int> strip { -1 };
        juce::AudioBuffer<float> buffer;
        std::atomic<int> written { 0 };
    };
    MicCheck micCheck;
    void startMicCheck (int strip, double seconds);   // ignored while a check is running

    // Named strip presets (message thread only): a strip's sound saved under a
    // name, persisted in the session file by Session::save/apply. Applying one to
    // a different strip is supported; see ChannelStrip::loadPreset for what a
    // preset does and does not carry.
    struct NamedStripPreset
    {
        juce::String name;
        omx::StripPreset preset;
    };
    std::vector<NamedStripPreset> stripPresets;

    juce::StringArray getStripPresetNames() const;
    const omx::StripPreset* findStripPreset (const juce::String& name) const;
    bool saveStripPreset (const juce::String& name, int strip);   // false: bad name/strip; overwrites a preset of the same name
    int applyStripPreset (const juce::String& name, int strip);   // returns missing-plugin count, or -1 if not found / bad strip
    int applyStripPreset (int presetIndex, int strip);
    bool deleteStripPreset (const juce::String& name);

    // Solo (message thread / audio thread). getMonitorBus returns the monitor bus
    // index or -1. isStripMutedBySolo is true when the solo action (not the strip's
    // own mute) silences this strip on the monitor bus: something is soloed, this
    // strip isn't soloed, and it isn't solo-safe-and-routed-to-the-monitor-bus.
    int getMonitorBus() const noexcept;
    // Solo listens after the fader (AFL, false) or before it (PFL, true): with PFL a soloed
    // strip is heard at its pre-fader level, so you can check it with its fader down.
    std::atomic<bool> soloPreFader { false };
    bool isSoloActive() const noexcept;
    bool isStripMutedBySolo (int strip) const noexcept;

    // Monitor section (any thread): acts on the monitor bus only. Dim drops it by
    // monitorDimDb, mono sums it to check how the mix folds down, and alt speakers send it to
    // another output pair of the main device (monitorAltPair, -1 = none set) instead of its own.
    std::atomic<bool>  monitorDim { false }, monitorMono { false }, monitorAlt { false };
    std::atomic<float> monitorDimDb { -20.0f };
    std::atomic<int>   monitorAltPair { -1 };

    // Talkback (any thread): while talkbackOn, talkbackStrip is heard at unity on every bus
    // with talkbackBus set, before its mute and fader, so a host can talk to the guests'
    // headphones with the mic muted on the stream.
    // Fader groups (DCA, any thread): each link group's master fader and mute, applied on top of
    // the members' own faders (ChannelStrip::groupDb / Bus::groupDb). Index 0 = no group, unused.
    std::array<std::atomic<float>, ChannelStrip::numLinkGroups + 1> groupFaderDb {};
    std::array<std::atomic<bool>,  ChannelStrip::numLinkGroups + 1> groupMute {};
    std::array<std::atomic<float>, ChannelStrip::numLinkGroups + 1> busGroupFaderDb {};
    std::array<std::atomic<bool>,  ChannelStrip::numLinkGroups + 1> busGroupMute {};

    std::atomic<bool> talkbackOn { false };
    std::atomic<int>  talkbackStrip { -1 };
    std::array<std::atomic<bool>, kNumBuses> talkbackBus {};

    // Mix-minus (message thread): routes every active strip except `caller` to `bus` and the
    // caller off it, and stops feeds from other buses into it (they would carry the caller
    // back). The caller then hears everyone but themselves. Returns false for bad indices.
    bool applyMixMinus (int bus, int caller);

    // The direct send is cleared on locking. Other sends are suspended while a feed
    // would take their audio to a protected bus. Returns the blocking bus or -1.
    void setRouteProtected (int strip, int bus, bool protect);
    int blockedDestination (int strip, int bus) const noexcept;

    // Bus names and groups (message thread). 8 fixed slots: A1-A4 hardware and
    // B1-B4 virtual (omx::isVirtualBusSlot). Once B1-B4 are taken, a virtual bus
    // may borrow a free hardware slot (Bus::borrowed); hardware never borrows.
    // getBusName returns the custom name when one is set, otherwise the default;
    // setBusName with an empty string clears the custom name back to the default.
    // findNextFreeSlotInGroup returns the slot the next bus of that group takes,
    // or -1 when there is none. Groups are never name-based.
    juce::String getBusName (int bus) const;
    juce::String getBusId (int bus) const;   // "A1", "B2"...; ignores a custom name
    void setBusName (int bus, const juce::String& name);
    int findNextFreeSlotInGroup (bool virtualGroup) const noexcept;
    bool isVirtualBus (int bus) const noexcept;
    juce::String borrowedBusName (int slot) const;   // "B5", "B6"... for a (would-be) borrowed slot
    std::array<int, kNumBuses> getBusDisplayOrder() const;   // A buses, then B1-B4, then borrowed ones, each group sorted by busRank

    // Where the user dragged each bus within its group (message thread; saved in the session).
    // All 0 = the default order. moveBus puts `bus` where `toBus` is; both must be in the same group.
    std::array<int, kNumBuses> busRank {};
    void moveBus (int bus, int toBus);

    // Left-to-right order of the user strips on the desk (message thread; saved in the session).
    // moveStrip puts `strip` where `toStrip` is, shifting the ones between.
    std::array<int, kNumUserStrips> stripOrder { 0, 1, 2, 3, 4, 5, 6, 7 };
    void moveStrip (int strip, int toStrip);
    // Every strip as the desk shows it: the virtual cable strip, then the user strips in stripOrder.
    std::array<int, kNumStrips> getStripDisplayOrder() const;
    // 1-based place of a user strip among the active ones on the desk: "Input 2" is the second from the left.
    int getStripNumber (int strip) const;

    // CPU meter (any thread): audio-thread CPU usage as a percentage of
    // real time, smoothed with an exponential moving average (see
    // engine/CpuMeter.h). 100% means the engine used the whole block
    // duration; over 100% means it overran real time. 0 before the first
    // audio block has been measured.
    double getCpuUsagePercent() const noexcept { return cpuUsagePercent.load (std::memory_order_relaxed); }

    ChannelStrip& getStrip (int i) noexcept { return *strips[(size_t) i]; }
    Bus& getBus (int i) noexcept { return buses[(size_t) i]; }
    const Bus& getBus (int i) const noexcept { return buses[(size_t) i]; }

    // Main device: active input channel names and output pair names.
    juce::StringArray getActiveInputNames() const;
    juce::StringArray getActiveOutputPairNames() const;

    // Other Windows devices (WASAPI shared), rescanned on each call.
    juce::StringArray getWindowsInputNames();
    juce::StringArray getWindowsOutputNames();

    // Message thread: routing changes. Return false + error text on failure.
    void setStripSourceNone (int strip);
    void setStripSourceAsioReturn (int strip, int pair);
    void setStripSourceMain (int strip, int channel, int rightChannel = -1);   // rightChannel >= 0: stereo pair
    bool setStripSourceDevice (int strip, const juce::String& deviceName, juce::String& error);
    bool setStripSourceApp (int strip, const juce::String& exeName, juce::String& error);
    bool addStripApp (int strip, const juce::String& exeName, juce::String& error, float db = 0.0f, bool muted = false);
    void removeStripApp (int strip, const juce::String& exeName);
    bool setStripSourceDesktop (int strip, juce::String& error);
    bool setStripSourceLoopback (int strip, const juce::String& endpointId, const juce::String& name, juce::String& error);

    // Output devices OpenMix itself plays into (main device and bus devices). Capturing one of
    // them on a strip that feeds a bus would loop the sound back on itself.
    juce::StringArray getOwnOutputDeviceNames() const;

    // Where a captured app's own output goes, so it isn't heard twice ("" = leave it alone).
    juce::String repairIsolation (int strip, const juce::String& exe, const juce::String& expectedId);
    bool setStripAppOutput (int strip, const juce::String& deviceId, const juce::String& deviceName, juce::String& error);
    bool isRenderDeviceCapturedOnOtherStrip (int forStrip, const juce::String& deviceId, const juce::String& deviceName) const;
    bool findUnusedVirtualCableForAppIsolation (int forStrip, juce::String& deviceId, juce::String& deviceName) const;
    // APP 2X uses observed render sessions and current, unblocked signal paths.
    using BusOutputs = std::array<juce::String, kNumBuses>;
    BusOutputs liveBusOutputs() const;
    int appPlaybackOverlap (int strip, const ChannelStrip::AppInput&, const BusOutputs&) const;
    void updateAppPlayback (const AppPlaybackSnapshot&);
    void pollCaptureRecovery (bool cancel = false);
    void undoAppRedirect (int strip);        // puts the app back on the Windows default output
    void undoAllAppRedirects();              // on shutdown

    // Strips and buses on demand (message thread). addStrip returns the index or -1 if full
    // (only allocates regular user strips 0..kNumUserStrips-1; kVirtualCableStrip is reserved
    // for the temporary virtual-cable workaround until EV driver signing is funded).
    int  addStrip();
    void removeStrip (int strip);            // clears it (plugins, source, settings) and hides it
    void setVirtualCableStripActive (bool active);
    void addBus (int bus, bool virtualGroup = false);   // virtualGroup in a hardware slot = borrowed
    void removeBus (int bus);
    void setMonitorBus (int bus);            // -1 = none
    int  getNumActiveStrips() const;
    int  getNumActiveUserStrips() const;
    int  getNumActiveBuses() const;
    juce::String getStripName (int strip) const;

    void setBusOff (int bus);
    void setBusMainPair (int bus, int pair);
    // A restored session must remember unplugged devices. An interactive change
    // keeps the current output connected until the replacement opens.
    enum class DeviceChange { Restore, Select, RetryDefault };
    bool setBusDevice (int bus, const juce::String& deviceName, juce::String& error,
                       DeviceChange change = DeviceChange::Restore);
    // Message thread. Reopens a device bus; false if exclusive was asked for but Windows refused it.
    bool setBusExclusive (int bus, bool exclusive);
    bool isBusSinkExclusive (int bus) const;
    void setBusVirtualDriver (int bus);
    DriverBridge& getDriverBridge() noexcept { return driverBridge; }

    // Bus-to-bus feeds (message thread). setBusFeed returns false when src == dst or the feed
    // would make a loop (dst already reaches src); turning a feed off always works.
    bool busFeedWouldLoop (int src, int dst) const noexcept;
    bool setBusFeed (int src, int dst, bool on);

    // Message thread, call every couple of seconds. Drops sources/outputs that died
    // (device unplugged or stalled, app closed, capture stream invalidated) and reconnects
    // them as soon as the device or app is back.
    void maintainSources (bool background = false);
    void pollDeviceRecovery (bool cancel = false);
    bool beginMainRecovery (bool force = false);
    juce::String pollMainRecovery (bool cancel = false);
    // Message thread. Retry an unusable small exclusive period at the device default.
    juce::String recoverExclusiveOutput();
    // Some inactive WASAPI sessions still report that their thread is playing.
    bool mainCallbackStalled() const noexcept;
    int deviceDropouts() const noexcept;
    unsigned deviceGeneration() const noexcept { return audioGeneration.load(); }
    juce::String restartAudioDevices();
    void reopenExternalDevices();   // closes every extra device, app and loopback stream, then reopens them

    double getSampleRate() const noexcept { return currentSampleRate.load(); }
    int getMaxBlockSize() const noexcept { return maxBlockSizeAtomic.load (std::memory_order_relaxed); }
    double getOutputLatencySeconds() const noexcept
    {
        if (auto* dev = deviceManager.getCurrentAudioDevice())
            return (double) dev->getOutputLatencyInSamples() / juce::jmax (1.0, dev->getCurrentSampleRate());
        return 0.0;
    }
    void setPluginSandboxEnabled (bool enabled);
    void setLowLatencyExternalIo (bool enabled);
    bool isLowLatencyExternalIo() const noexcept { return lowLatencyExternal.load (std::memory_order_relaxed); }

    // Message thread diagnostics: dropouts on extra devices / app captures since start.
    juce::StringArray getDisconnectedDevices() const;
    int getLinkDropouts() const;
    uint64_t callbackOverruns() const noexcept { return overBudget.load(); }
    int longestCallbackUs() const noexcept { return worstMicros.load(); }
    int callbackP999Us() const noexcept;
    juce::String getDropoutBreakdown (bool withRates = false) const;
    void resetDropoutCounters();

    struct HealthPoint
    {
        juce::uint32 timeMs = 0;
        float cpuPct = 0.0f, peakPct = 0.0f;
        int deviceDropoutDelta = 0;
        float maxBridgeMs = 0.0f;
        int dropoutDelta = 0;
        uint64_t lateBlocks = 0;
    };
    struct BridgeHealthRow
    {
        juce::String name;
        bool isInput = true;
        float delayMs = 0.0f, fillMs = 0.0f;
        int underruns = 0;
        int overruns = 0;
        float ratioPpm = 0.0f;
        int writerBlock = 0;
        int readerBlock = 0;
        ClockBridge::Fault under, over;
        uint64_t connectionId = 0;
    };
    struct AudioEvent
    {
        juce::String time, source, details;
        juce::int64 timestamp = 0;
        enum Kind { other, deviceXrun, underrun, overrun, memoryGrowth, discontinuity };
        int kind = other, count = 0;
        bool coincident = false;
        // Runtime-only identity. Never correlate across restarts or clock switches.
        uint64_t link = 0;
        double atMs = 0;
    };
    struct MemoryTrend
    {
        std::array<int, 16> samples {};
        int size = 0;
        bool growing = false;
        bool push (int mib);
        int current() const { return size ? samples[(size_t) size - 1] : 0; }
        int change() const { return current() - samples[0]; }
    };
    const MemoryTrend& memoryTrend() const { return memory; }
    juce::String privateReport() const;
    void openEventHistory (const juce::File&);
    void saveEventHistory (bool flush = false);
    const std::vector<AudioEvent>& getAudioEvents() const { return events; }
    void clearAudioEvents();
    struct DropoutReport
    {
        int device = 0;
        std::vector<BridgeHealthRow> links;  // changes during this sample, not lifetime totals
    };
    struct SignalPath
    {
        juce::String name, state, detail, exe;
        int strip = -1;
    };
    std::vector<SignalPath> getSignalPaths (int onlyStrip = -1, int onlyBus = -1) const;
    std::vector<SignalPath> preflight (int recordWhat, bool mixdown) const;
    static SignalPath recordingStorageCheck (const juce::File&);
    struct Highlights
    {
        unsigned strips = 0, buses = 0;
        bool operator== (const Highlights&) const = default;
    };
    Highlights traceRoutes (int strip, int bus) const noexcept;
    juce::String diagnostics() const;
    juce::String restartCapture (int strip, const juce::String& exe);
    juce::String checkAfterWake (bool background = false);
    struct PreviousLink
    {
        uint64_t id;
        int underruns, overruns;
    };
    // Zero means keep the current size. Only offer sizes advertised by this driver.
    static int recommendBuffer (const std::vector<HealthPoint>&, int current, const juce::Array<int>& sizes);
    int suggestedBuffer() const;
    juce::String applySuggestedBuffer (int frames);
    DropoutReport sampleHealthTimeline();
    std::vector<HealthPoint> getHealthTimeline() const;
    std::vector<BridgeHealthRow> getBridgeHealthRows (bool collectFaults = false) const;

    // True when the main device takes input and output from two different Windows devices.
    // JUCE doesn't correct clock drift between those, which causes periodic crackles.
    bool mainDeviceHasSplitClocks() const;

    // Headless / test audio-graph execution without requiring a physical audio device.
    void prepareOffline (double sampleRate, int maxBlockSize);
    // Optional callback diagnostics. The reference policy reproduces the previous
    // worker threshold for sample and timing comparisons in the offline harness.
    struct OfflineTiming
    {
        int workers = 0, parks = 0;
        double waitUs = 0;
    };
    void processOfflineBlock (const float* const* inputs, int numInputs,
                              float* const* outputs, int numOutputs, int numSamples,
                              OfflineTiming* timing = nullptr, bool referenceDispatch = false);

private:
    struct BusRoutes
    {
        unsigned feeds[kNumBuses] {}, reach[kNumBuses] {};
        bool feedsBus (int from, int to) const noexcept { return (feeds[from] & (1u << to)) != 0; }
    };
    BusRoutes busRoutes() const noexcept;
    void rememberSinkRatio (Bus& bus, const DeviceOutputSink* sink);
    void audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                           float* const* outputs, int numOutputs,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;

    void processChunk (const float* const* inputs, int numInputs,
                       float* const* outputs, int numOutputs, int offset, int numSamples) noexcept;

    juce::AudioIODeviceType* getWindowsAudioType();
    juce::AudioIODeviceType* getWindowsLowLatencyAudioType();
    juce::AudioIODeviceType* getWindowsExclusiveAudioType();

    struct MainDeviceManager final : juce::AudioDeviceManager, private juce::AudioIODeviceType::Listener
    {
        void createAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>&) override;
        void audioDeviceListChanged() override;
    };
    MainDeviceManager deviceManager;
    friend struct RecoveryHarness;
    struct DeviceJob
    {
        int slot = -1;
        unsigned generation = 0;
        double rate = 0, seed = 1;
        bool low = false, exclusive = false, retryDefault = false;
        SourceType type = SourceType::None; // None identifies an output
        juce::String name, id, resolved;
        std::unique_ptr<ExternalSource> input;
        std::unique_ptr<DeviceOutputSink> output;
        bool stillWanted (MixerEngine&) const;
        void open();
    };
    std::array<std::future<DeviceJob>, kNumStrips + kNumBuses> reconnects;
    unsigned reconnectGeneration = 0;
    void queueDevice (int slot, SourceType, bool retryDefault = false);
    struct MainJob
    {
        juce::AudioDeviceManager::AudioDeviceSetup setup;
        juce::String driver;
        std::unique_ptr<juce::AudioIODevice> opened;
        unsigned generation = 0;
        bool force = false;
    };
    std::future<MainJob> mainJob;
    bool mainCancelled = false;
    juce::String previousDriver;
    juce::AudioDeviceManager::AudioDeviceSetup previousAudio;
    juce::AudioPluginFormatManager formatManager;
    std::unique_ptr<PluginScanner> scanner;   // after formatManager: stops before it goes away
    std::unique_ptr<juce::AudioIODeviceType> windowsType;         // shared WASAPI fallback for extra devices
    std::unique_ptr<juce::AudioIODeviceType> windowsLowLatType;   // IAudioClient3 low-latency WASAPI for extra devices
    std::unique_ptr<juce::AudioIODeviceType> windowsExclusiveType;   // for device buses set to exclusive mode
    std::atomic<bool> lowLatencyExternal { true };

    std::array<std::unique_ptr<ChannelStrip>, kNumStrips> strips;
    std::array<Bus, kNumBuses> buses;
    std::array<VoicePadProcessor, kNumBuses> busPad {
        VoicePadProcessor { buses[0].pad }, VoicePadProcessor { buses[1].pad },
        VoicePadProcessor { buses[2].pad }, VoicePadProcessor { buses[3].pad },
        VoicePadProcessor { buses[4].pad }, VoicePadProcessor { buses[5].pad },
        VoicePadProcessor { buses[6].pad }, VoicePadProcessor { buses[7].pad }
    };

    Recorder recorder;
    ReplayBuffer replay;
    Soundboard soundboard;
    MediaPlayer mediaPlayer;
    DriverBridge driverBridge;
    std::array<juce::SmoothedValue<float>, kNumBuses> soundSend;
    std::array<juce::SmoothedValue<float>, kNumBuses> mediaSend;
    float mediaDuckEnv = 1.0f;
    float mediaDuckHoldSec = 0.0f;

    std::array<juce::AudioBuffer<float>, omx::drv::kNumVirtualRenderInputs> asioReturns;
    std::array<juce::AudioBuffer<float>, kNumStrips> stripBuffers, preBuffers, sourceBuffers, directBuffers;
    std::array<bool, kNumStrips> directThisBlock {};
    juce::AudioBuffer<float> busBuffer, soundBuffer, soundScratchBuffer, talkBuffer;
    std::array<juce::SmoothedValue<float>, kNumStrips> soundboardDuckGain;
    std::array<juce::SmoothedValue<float>, kNumBuses> talkGain;
    // Private monitor audio never enters the feed graph or its stateful processors.
    juce::AudioBuffer<float> monitorMix;
    std::array<bool, kNumBuses> hasMonitorAudio {}, hadMonitorAudio {};
    std::array<omx::TruePeakLimiter, kNumBuses> busTp, monitorTp;
    std::array<AudioSafety::SafetyLimiter, kNumBuses> monitorLimiter;
    std::array<juce::SmoothedValue<float>, kNumBuses> busTpMix, monitorDimGain, monitorMonoMix;
    omx::Automixer<kNumStrips> automixer;
    std::array<juce::SmoothedValue<float>, kNumBuses> busGain, busPanLSm, busPanRSm;
    std::array<std::unique_ptr<DelayLine>, kNumBuses> busAlignLine;
    std::array<Biquad, kNumStrips> duckScHpf, duckScLpf;
    std::array<float, kNumStrips> lastDuckScHpf {}, lastDuckScLpf {};
    std::array<AudioSafety::SafetyLimiter, kNumBuses> busLimiter;
    std::array<omx::LoudnessNormaliser, kNumBuses> busNorm;
    std::array<omx::RmsMeter, kNumBuses> busRmsL;
    std::array<omx::RmsMeter, kNumBuses> busRmsR;
    std::array<omx::ParametricEq, kNumBuses> busEq;
    std::array<omx::Compressor, kNumBuses> busComp;
    std::array<juce::SmoothedValue<float>, kNumBuses> busEqMix, busCompMix;   // on/off crossfades
    std::array<bool, kNumBuses> busEqWasOn {};
    std::array<int, kNumBuses> busSilentSamples {};
    std::array<bool, kNumBuses> busOutSilent {};
    std::array<juce::AudioBuffer<float>, kNumBuses> busDryBuffers;             // dry copy while fading
    juce::AudioBuffer<float> mixRecordBuffer;                                  // combined stereo mixdown for Recorder
    std::array<std::array<juce::SmoothedValue<float>, kNumBuses>, kNumStrips> sendGain, sendPanSm;
    std::array<std::array<juce::SmoothedValue<float>, kNumBuses>, kNumBuses> feedGain;   // [src][dst]

    struct AudioWorkerPool;
    std::unique_ptr<AudioWorkerPool> workerPool;
    void processStripTask (int s, const float* const* inputs, int numInputs, int offset, int n, int talkStrip, double sr) noexcept;
    void processBusTask (int b, int n) noexcept;

    // CPU meter (see the public getters above).
    omx::CpuMeter cpuMeter;
    std::atomic<uint64_t> overBudget { 0 };
    std::atomic<int> worstMicros { 0 };
    omx::CallbackHistogram callbackTimes;
    uint64_t lastLateBlocks = 0;
    std::atomic<float> cpuUsagePercent { 0.0f }, intervalPeakPct { 0.0f };
    std::atomic<unsigned> audioGeneration { 0 };
    std::atomic<int> initialXruns { 0 };
    std::atomic<juce::AudioIODevice*> firstBlockDevice { nullptr };
    void setBridgeRunning (bool);

    mutable juce::CriticalSection healthLock;
    std::vector<HealthPoint> healthTimeline;
    // Only the message thread reads or updates history and pending recovery.
    std::vector<AudioEvent> events;
    MemoryTrend memory;
    juce::uint32 lastMemoryMs = 0;
    void sampleMemory();
    void addEvent (const juce::String&, const juce::String&, double ageMs = 0,
                   int kind = AudioEvent::other, int count = 0, uint64_t link = 0, double atMs = 0);
    void trimEvents();
    juce::File historyFile;
    std::future<bool> historyWrite;
    bool historyDirty = false;
    struct Recovery
    {
        std::future<std::unique_ptr<AppLoopbackSource>> pending;
        int strip = -1;
        juce::String exe;
        uint64_t id = 0, frames = 0;
        uint32_t pid = 0;
    } recovery;
    std::vector<PreviousLink> previousLinks;
    int lastDeviceDropouts = 0;
    unsigned sampledGeneration = 0;

    int maxBlock = 512;
    std::atomic<int> maxBlockSizeAtomic { 512 };
    std::atomic<double> currentSampleRate { 48000.0 };
    ExclusiveStartup exclusiveStartup;
    CallbackWatchdog mainCallback;
};
