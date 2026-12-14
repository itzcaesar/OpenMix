#pragma once

#include <JuceHeader.h>

// App-wide preferences (not part of the mixer session), saved in %APPDATA%\OpenMix\settings.xml.
class AppSettings
{
public:
    static AppSettings& get();

    bool startWithWindows() const;
    void setStartWithWindows (bool);          // writes the per-user Run key (no admin rights needed)

    bool startMinimized() const               { return props->getBoolValue ("startMinimized", false); }
    void setStartMinimized (bool b)           { props->setValue ("startMinimized", b); props->saveIfNeeded(); }

    // Closing the window keeps OpenMix (and your audio) running in the tray.
    bool closeToTray() const                  { return props->getBoolValue ("closeToTray", true); }
    void setCloseToTray (bool b)              { props->setValue ("closeToTray", b); props->saveIfNeeded(); }

    // Restart the audio engine by itself: 0 off, 1 when the main device stops (unplugged,
    // driver reset), 2 also whenever Windows' list of audio devices changes.
    int autoRestart() const                   { return juce::jlimit (0, 2, props->getIntValue ("autoRestart", 0)); }
    void setAutoRestart (int mode)            { props->setValue ("autoRestart", mode); props->saveIfNeeded(); }

    bool alwaysOnTop() const                  { return props->getBoolValue ("alwaysOnTop", false); }
    void setAlwaysOnTop (bool b)              { props->setValue ("alwaysOnTop", b); props->saveIfNeeded(); }

    // Locks the desk against mouse changes (menus, scenes and hotkeys still work).
    bool lockControls() const                 { return props->getBoolValue ("lockControls", false); }
    // Classic compact knob UI ("Simple") vs Pro-series interactive UI ("Advanced") for processor popups.
    bool simpleProcessorUi() const            { return props->getBoolValue ("simpleProcessorUi", false); }
    void setSimpleProcessorUi (bool b)        { props->setValue ("simpleProcessorUi", b); props->saveIfNeeded(); }
    // Scene fade time in ms (0 = scenes switch at once).
    int sceneFadeMs() const                   { return juce::jlimit (0, 10000, props->getIntValue ("sceneFadeMs", 0)); }
    void setSceneFadeMs (int ms)              { props->setValue ("sceneFadeMs", ms); props->saveIfNeeded(); }
    void setLockControls (bool b)             { props->setValue ("lockControls", b); props->saveIfNeeded(); }

    // A settings file loaded at every start instead of the last session (empty = off).
    juce::File startupSessionFile() const
    {
        const auto path = props->getValue ("startupSession");
        return juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File();
    }
    void setStartupSessionFile (const juce::File& f) { props->setValue ("startupSession", f.getFullPathName()); props->saveIfNeeded(); }

    // On by default: contacts GitHub Releases once on startup and periodically for new builds.
    bool checkForUpdates() const              { return props->getBoolValue ("checkForUpdates", true); }
    void setCheckForUpdates (bool b)          { props->setValue ("checkForUpdates", b); props->saveIfNeeded(); }

    // Phone / browser remote and WebSocket API (RemoteServer). Off by default.
    bool wsEnabled() const                    { return props->getBoolValue ("wsEnabled", false); }
    void setWsEnabled (bool b)                { props->setValue ("wsEnabled", b); props->saveIfNeeded(); }
    int wsPort() const                        { return props->getIntValue ("wsPort", 8080); }
    void setWsPort (int p)                    { props->setValue ("wsPort", p); props->saveIfNeeded(); }
    bool wsRequirePin() const                 { return props->getBoolValue ("wsRequirePin", false); }
    void setWsRequirePin (bool b)             { props->setValue ("wsRequirePin", b); props->saveIfNeeded(); }
    juce::String wsPin() const
    {
        auto p = props->getValue ("wsPin").retainCharacters ("0123456789");
        if (p.length() < 4)
        {
            p = juce::String (juce::Random::getSystemRandom().nextInt ({ 100000, 999999 }));
            props->setValue ("wsPin", p);
            props->saveIfNeeded();
        }
        return p.substring (0, 8);
    }
    void setWsPin (const juce::String& pin)
    {
        const auto clean = pin.retainCharacters ("0123456789").substring (0, 8);
        if (clean.length() >= 4)
        {
            props->setValue ("wsPin", clean);
            props->saveIfNeeded();
        }
    }
    juce::String regenerateWsPin()
    {
        const auto p = juce::String (juce::Random::getSystemRandom().nextInt ({ 100000, 999999 }));
        props->setValue ("wsPin", p);
        props->saveIfNeeded();
        return p;
    }

    // Foreground app scene auto-switching (scenes with autoAppExe set recall when that .exe is focused).
    bool autoSceneSwitchEnabled() const       { return props->getBoolValue ("autoSceneSwitch", true); }
    void setAutoSceneSwitchEnabled (bool b)   { props->setValue ("autoSceneSwitch", b); props->saveIfNeeded(); }

    // Crash-safe plugin loading: load a plugin in a child process first, and
    // only load it in the mixer if the child survived. On by default.
    bool pluginProbeEnabled() const           { return props->getBoolValue ("pluginProbeEnabled", true); }
    void setPluginProbeEnabled (bool b)       { props->setValue ("pluginProbeEnabled", b); props->saveIfNeeded(); }

    // Low-latency WASAPI IAudioClient3 + tight ClockBridge headroom for secondary Windows devices
    // (2.4 GHz wireless dongles, USB mics, bus outputs) and process/desktop capture. On by default.
    bool lowLatencyExternalIo() const         { return props->getBoolValue ("lowLatencyExternalIo", true); }
    void setLowLatencyExternalIo (bool b)     { props->setValue ("lowLatencyExternalIo", b); props->saveIfNeeded(); }

    // Out-of-process plugin audio sandbox: isolates plugin audio crashes at the cost of
    // +2 audio blocks of latency per chain and duplicate plugin instances. Off by default
    // for zero-IPC-latency in-process hosting.
    bool pluginSandboxEnabled() const         { return props->getBoolValue ("pluginSandboxEnabled", false); }
    void setPluginSandboxEnabled (bool b)     { props->setValue ("pluginSandboxEnabled", b); props->saveIfNeeded(); }

    // Custom plugin scan folders (semicolon-delimited FileSearchPath string).
    // While pluginScanPathsSet is false, PluginScanner uses the OS/format defaults.
    bool hasCustomPluginScanPaths() const     { return props->getBoolValue ("pluginScanPathsSet", false); }
    juce::String pluginScanPathsRaw() const   { return props->getValue ("pluginScanPaths"); }
    void setPluginScanPathsRaw (const juce::String& raw)
    {
        props->setValue ("pluginScanPathsSet", true);
        props->setValue ("pluginScanPaths", raw);
        props->saveIfNeeded();
    }
    void clearCustomPluginScanPaths()
    {
        props->removeValue ("pluginScanPathsSet");
        props->removeValue ("pluginScanPaths");
        props->saveIfNeeded();
    }

    bool deskFolded() const                   { return props->getBoolValue ("deskFolded", false); }
    void setDeskFolded (bool b)               { props->setValue ("deskFolded", b); props->saveIfNeeded(); }

    // Recorder: 0 = every bus, 1 = every strip, 2 = buses and strips (default)
    int recordWhat() const                    { return juce::jlimit (0, 2, props->getIntValue ("recordWhat", 2)); }
    void setRecordWhat (int w)                { props->setValue ("recordWhat", juce::jlimit (0, 2, w)); props->saveIfNeeded(); }

    // Also record a single combined Mix file alongside the separated stem tracks (default on).
    bool recordMixdown() const                { return props->getBoolValue ("recordMixdown", true); }
    void setRecordMixdown (bool on)           { props->setValue ("recordMixdown", on); props->saveIfNeeded(); }

    // Recording container format: 0 = WAV (default), 1 = FLAC (lossless), 2 = MP3 (320 kbps).
    int recordFormat() const                  { return juce::jlimit (0, 2, props->getIntValue ("recordFormat", 0)); }
    void setRecordFormat (int fmt)            { props->setValue ("recordFormat", juce::jlimit (0, 2, fmt)); props->saveIfNeeded(); }

    // Bit depth for recordings and replays: 16, 24 (default), or 32 (32-bit IEEE float, WAV only).
    int recordBitDepth() const
    {
        const int b = props->getIntValue ("recordBitDepth", 24);
        return (b == 16 || b == 32) ? b : 24;
    }
    void setRecordBitDepth (int bits)
    {
        props->setValue ("recordBitDepth", (bits == 16 || bits == 32) ? bits : 24);
        props->saveIfNeeded();
    }

    // Custom recordings directory (empty = Documents\OpenMix Recordings).
    juce::File recordingsFolder() const
    {
        const auto path = props->getValue ("recordingsFolder");
        return juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File();
    }
    void setRecordingsFolder (const juce::File& f)
    {
        props->setValue ("recordingsFolder", f.getFullPathName());
        props->saveIfNeeded();
    }

    // Replay buffer: seconds kept (0 = off), source bus, and multi-track stem capture toggle
    int replaySeconds() const                 { return juce::jlimit (0, 300, props->getIntValue ("replaySeconds", 0)); }
    void setReplaySeconds (int s)             { props->setValue ("replaySeconds", juce::jlimit (0, 300, s)); props->saveIfNeeded(); }
    int replayBus() const                     { return props->getIntValue ("replayBus", 3); }   // B1
    void setReplayBus (int b)                 { props->setValue ("replayBus", b); props->saveIfNeeded(); }
    bool replayMultiTrack() const             { return props->getBoolValue ("replayMultiTrack", false); }
    void setReplayMultiTrack (bool b)         { props->setValue ("replayMultiTrack", b); props->saveIfNeeded(); }

    // OBS WebSocket v5 auto-sync (DMCA Safe auto-guard + optional scene sync)
    bool obsEnabled() const                   { return props->getBoolValue ("obsEnabled", false); }
    void setObsEnabled (bool b)               { props->setValue ("obsEnabled", b); props->saveIfNeeded(); }
    juce::String obsHost() const              { return props->getValue ("obsHost", "127.0.0.1"); }
    void setObsHost (const juce::String& h)   { props->setValue ("obsHost", h.trim().isEmpty() ? "127.0.0.1" : h.trim()); props->saveIfNeeded(); }
    int obsPort() const                       { return juce::jlimit (1, 65535, props->getIntValue ("obsPort", 4455)); }
    void setObsPort (int p)                   { props->setValue ("obsPort", juce::jlimit (1, 65535, p)); props->saveIfNeeded(); }
    juce::String obsPassword() const          { return props->getValue ("obsPassword", ""); }
    void setObsPassword (const juce::String& p) { props->setValue ("obsPassword", p); props->saveIfNeeded(); }
    bool obsAutoDmca() const                  { return props->getBoolValue ("obsAutoDmca", true); }
    void setObsAutoDmca (bool b)              { props->setValue ("obsAutoDmca", b); props->saveIfNeeded(); }
    bool obsSyncScenes() const                { return props->getBoolValue ("obsSyncScenes", false); }
    void setObsSyncScenes (bool b)            { props->setValue ("obsSyncScenes", b); props->saveIfNeeded(); }

    // Hardware media keys (VK_MEDIA_*) & Windows SMTC overlay for OpenMix Media Player
    bool mediaKeysEnabled() const             { return props->getBoolValue ("mediaKeysEnabled", true); }
    void setMediaKeysEnabled (bool b)         { props->setValue ("mediaKeysEnabled", b); props->saveIfNeeded(); }

    // Soundboard column in the console
    bool soundboardShown() const              { return props->getBoolValue ("soundboardShown", true); }
    void setSoundboardShown (bool b)          { props->setValue ("soundboardShown", b); props->saveIfNeeded(); }
    bool sidebarShown() const                 { return props->getBoolValue ("sidebarShown", true); }
    void setSidebarShown (bool b)             { props->setValue ("sidebarShown", b); props->saveIfNeeded(); }

    // Meter peak-hold ballistics: 0 = Off, 1 = Standard (1.5 s), 2 = Long (4.0 s), 3 = Infinite (click meter to reset).
    // Fader caps: graphite (default) or cream like the app icon.
    bool creamFaderCaps() const               { return props->getBoolValue ("creamFaderCaps", false); }
    void setCreamFaderCaps (bool b)           { props->setValue ("creamFaderCaps", b); props->saveIfNeeded(); }

    // The red "N xruns" badge in the status bar (dropouts are still counted and logged when hidden).
    bool showDropoutBadge() const             { return props->getBoolValue ("showDropoutBadge", true); }
    void setShowDropoutBadge (bool b)         { props->setValue ("showDropoutBadge", b); props->saveIfNeeded(); }

    int meterPeakHoldMode() const             { return juce::jlimit (0, 3, props->getIntValue ("meterPeakHoldMode", 1)); }
    void setMeterPeakHoldMode (int m)         { props->setValue ("meterPeakHoldMode", juce::jlimit (0, 3, m)); props->saveIfNeeded(); }

    // Warn when an unmuted hardware input sends digital silence for 10 seconds (off by default).
    // Output devices whose "use exclusive mode?" offer was answered "Don’t ask again": never offered again.
    juce::StringArray exclusiveOfferDeclined() const { return juce::StringArray::fromLines (props->getValue ("exclusiveOfferDeclined")); }
    void addExclusiveOfferDeclined (const juce::String& device)
    {
        auto list = exclusiveOfferDeclined();
        list.addIfNotAlreadyThere (device);
        list.removeEmptyStrings();
        props->setValue ("exclusiveOfferDeclined", list.joinIntoString ("\n"));
        props->saveIfNeeded();
    }

    bool silenceAlertEnabled() const          { return props->getBoolValue ("silenceAlertEnabled", false); }
    void setSilenceAlertEnabled (bool b)      { props->setValue ("silenceAlertEnabled", b); props->saveIfNeeded(); }

    // Ask for confirmation before removing a strip or bus.
    bool confirmDestructiveActions() const    { return props->getBoolValue ("confirmDestructiveActions", true); }
    void setConfirmDestructiveActions (bool b) { props->setValue ("confirmDestructiveActions", b); props->saveIfNeeded(); }

    // Typography: embedded Inter + JetBrains Mono (on by default) and smooth symmetric AA (on by default).
    bool modernFont() const                   { return props->getBoolValue ("modernFont", true); }
    void setModernFont (bool b)               { props->setValue ("modernFont", b); props->saveIfNeeded(); }

    bool smoothFontAA() const                 { return props->getBoolValue ("smoothFontAA", true); }
    void setSmoothFontAA (bool b)             { props->setValue ("smoothFontAA", b); props->saveIfNeeded(); }

    // Per-strip and per-bus collapsed section bitmasks (0 = all sections expanded).
    int stripCollapsedMask (int index) const  { return props->getIntValue ("stripCollapsed_" + juce::String (index), 0); }
    void setStripCollapsedMask (int index, int mask)
    {
        props->setValue ("stripCollapsed_" + juce::String (index), mask);
        props->saveIfNeeded();
    }

    int busCollapsedMask (int index) const    { return props->getIntValue ("busCollapsed_" + juce::String (index), 0); }
    void setBusCollapsedMask (int index, int mask)
    {
        props->setValue ("busCollapsed_" + juce::String (index), mask);
        props->saveIfNeeded();
    }

    // Global hotkeys, as XML (GlobalHotkeys reads and writes it)
    juce::String hotkeysXml() const           { return props->getValue ("hotkeys"); }
    void setHotkeysXml (const juce::String& x) { props->setValue ("hotkeys", x); props->saveIfNeeded(); }
    // Floating windows (Mini, Big meters): picked channels, window state, open at start, on top.
    juce::String floatingValue (const juce::String& key) const { return props->getValue ("floating_" + key); }
    void setFloatingValue (const juce::String& key, const juce::String& v) { props->setValue ("floating_" + key, v); props->saveIfNeeded(); }

    static juce::File getLogFolder();
    // Select once at startup, before creating settings, engines or background threads.
    static bool useTemporaryProfile();
    static bool hasTemporaryProfile() noexcept;

    static constexpr const char* minimizedFlag = "--minimized";

private:
    AppSettings();
    std::unique_ptr<juce::PropertiesFile> props;
};
