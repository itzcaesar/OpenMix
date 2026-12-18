#pragma once

#include <JuceHeader.h>

class MixerEngine;
class ChannelStrip;
struct ProcessingParams;
struct VoicePadParams;

// Saves and restores the whole mixer (device, strips, plugins + their state, buses)
// to %APPDATA%\OpenMix\session.xml.
namespace Session
{
    juce::File getFile();
    juce::String takeError();

    // The session to start with: a file queued by Load / Reset settings (applied once, with the
    // previous session kept as session-backup.xml), else the "load on startup" file, else the last session.
    std::unique_ptr<juce::XmlElement> load();

    // Load settings / Reset settings: queue a file (nullptr = start fresh) for the next start.
    bool queueForNextStart (const juce::XmlElement* session);
    bool isSessionFile (const juce::File&);
    // reusePluginState: take each plugin's state from a cached copy when its state revision
    // hasn't changed instead of asking the plugin synchronously. For autosave and UI edits.
    void save (MixerEngine&, bool reusePluginState = false);
    void flush();   // waits for any pending background disk write to complete (call on shutdown)

    // Session history: autosave also keeps a copy at most every 5 minutes, the newest 20, in
    // %APPDATA%\OpenMix\History (Setup > Session history restores one). Newest first.
    juce::File getHistoryFolder();
    juce::File getWorkingFolder();
    bool saveWorkingSession (const juce::File& source, const juce::File& folder, juce::Time now);
    bool writeHistorySnapshot (const juce::File& folder, const juce::String& sessionText, juce::Time now);
    juce::Array<juce::File> getHistory (const juce::File& folder);
    juce::Time historyTime (const juce::File&);

    // Applies everything except the audio device (which MixerEngine::start handles).
    // loadPlugins = false skips plugin slots (safe mode after a crash while loading them).
    void apply (const juce::XmlElement&, MixerEngine&, bool loadPlugins = true);

    // Scenes: a snapshot of the mix only (not sources, devices or plugins), for quick recall.
    // `recall` picks what applyScene puts back (a scene's filter; undo uses RecallAll):
    //   Faders     - strip gain and faders, bus faders, soundboard volume
    //   Mutes      - strip mute, solo and SAFE, bus mute
    //   Sends      - strip sends to buses, bus-to-bus feeds, soundboard routing
    //   Processing - mono, polarity, built-in processing, plugins, voice pad, bus loudness and true-peak limiter
    enum SceneRecall : int { RecallFaders = 1, RecallMutes = 2, RecallSends = 4, RecallProcessing = 8, RecallAll = 15 };
    std::unique_ptr<juce::XmlElement> captureScene (MixerEngine&);
    void applyScene (const juce::XmlElement&, MixerEngine&, int recall = RecallAll);

    // Desk layouts: how the desk looks, not the mix. Strip and bus order, name plate colours and
    // icons, and each strip's and bus's collapsed sections and fold (the masks, by strip / bus index).
    // applyLayout returns false when the XML is not a layout; it sets the masks it finds.
    std::unique_ptr<juce::XmlElement> captureLayout (MixerEngine&, const juce::Array<int>& stripMasks, const juce::Array<int>& busMasks);
    bool applyLayout (const juce::XmlElement&, MixerEngine&, juce::Array<int>& stripMasks, juce::Array<int>& busMasks);
    juce::File getLayoutFolder();   // %APPDATA%\OpenMix\Layouts, one .xml per layout

    // Copy / paste a strip: name, colour, levels, voice pad, sends, processing and plugins
    // with their state. Not its source, mute or solo.
    // A/B compare: swaps the strip's processing with its other setup (the first swap makes B a copy of A).
    void swapProcessingAB (ChannelStrip&);

    std::unique_ptr<juce::XmlElement> copyStrip (MixerEngine&, int strip);

    // Per-app memory: give an app strip the settings it last had with that app (processing,
    // plugins, sends, fader, name). Its source stays. False when the app has no memory yet.
    bool recallAppMemory (MixerEngine&, int strip);
    void rememberApps (MixerEngine&);   // the app strips' settings now, into engine.appMemory

    // Strip templates: a strip's whole sound (processing, plugins, sends, fader) as a file in
    // getTemplateFolder(). Applying one keeps the strip's own name, colour, icon and source.
    juce::File getTemplateFolder();
    bool saveStripTemplate (MixerEngine&, int strip, const juce::String& name);
    bool applyStripTemplate (const juce::File&, MixerEngine&, int strip);
    void pasteStrip (const juce::XmlElement&, MixerEngine&, int strip);

    // Section presets: one built-in processor (Processor enum order, EQ includes HPF/LPF) or the
    // voice pad. Load returns false when the XML is not a preset for that section; other sections stay as they are.
    std::unique_ptr<juce::XmlElement> saveProcessorPreset (const ProcessingParams&, int processor, bool withFilters = true);
    bool loadProcessorPreset (const juce::XmlElement&, ProcessingParams&, int processor, bool withFilters = true);
    std::unique_ptr<juce::XmlElement> saveVoicePadPreset (const VoicePadParams&);
    bool loadVoicePadPreset (const juce::XmlElement&, VoicePadParams&);

    // Portable single-file Rig Bundle (.openmix ZIP archive): packs session.xml (strips, buses,
    // scenes + autoAppExe, strip presets, soundboard pad settings), global hotkeys, and optional
    // soundboard audio clips so a complete setup moves cleanly between PCs.
    std::unique_ptr<juce::XmlElement> createSessionXml (MixerEngine&, bool reusePluginState = false);
    bool exportRigBundle (MixerEngine&, const juce::File& targetBundle, bool includeAudioFiles, juce::String& error);
    bool importRigBundle (const juce::File& sourceBundle, MixerEngine&, juce::String& error);
}
