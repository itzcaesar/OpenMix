#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "app/GlobalHotkeys.h"
#include "ui/Theme.h"

struct BusAnalysis;

// The sidebar's sections besides the soundboard. Each one draws on the sidebar itself (no card),
// says how tall it wants to be at a width (preferredHeight), and calls onHeightChanged when that
// changes (a scene added, a strip removed). They refresh on a timer only while they show.

// What the panels ask the main window to do.
struct SidebarHooks
{
    std::function<void (int)> recallScene, storeScene, renameScene, deleteScene;
    std::function<void()> newScene;
    std::function<void (int from, int to)> moveScene;
    std::function<void()> toggleRecording, saveReplay, showRecordMenu;
    std::function<bool (const juce::String&)> addMarker;
    std::function<void()> openSoundboardBrowser, onSoundboardChanged;
    std::function<std::shared_ptr<BusAnalysis> (int bus)> analysisFor;
    std::function<void (const juce::String& exe)> giveAppAStrip;
    std::function<void()> editHotkeys;
    std::function<juce::StringArray()> stripNames, sceneNames;
};

class SidebarPanel : public juce::Component, protected juce::Timer
{
public:
    SidebarPanel (MixerEngine& e, SidebarHooks& h) : engine (e), hooks (h) {}
    virtual int preferredHeight (int width) const = 0;
    std::function<void()> onHeightChanged;

protected:
    void heightMayHaveChanged()
    {
        const int h = preferredHeight (getWidth() > 0 ? getWidth() : 280);
        if (h != lastHeight)
        {
            lastHeight = h;
            if (onHeightChanged)
                onHeightChanged();
        }
    }
    MixerEngine& engine;
    SidebarHooks& hooks;
    int lastHeight = -1;
};

// Every scene as a row: click to recall, the active one lit, its fade time as a badge.
// Drag a row to move the scene; right-click for store, rename and delete.
class ScenesPanel : public SidebarPanel
{
public:
    ScenesPanel (MixerEngine&, SidebarHooks&);
    int preferredHeight (int) const override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    int rowAt (int y) const;
    juce::Rectangle<int> rowBounds (int i) const;
    juce::TextButton newButton { "New scene" };
    int hover = -1, dragFrom = -1, dropAt = -1, shownCurrent = -2, shownCount = -1;
    juce::String shownNames;
};

// Strips down, buses across: click a cell to send that strip to that bus.
class RoutingGrid : public SidebarPanel
{
public:
    RoutingGrid (MixerEngine&, SidebarHooks&);
    int preferredHeight (int) const override;
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    std::vector<int> strips() const;
    std::vector<int> buses() const;
    juce::Rectangle<int> cell (int row, int col) const;
    int nameW() const { return juce::jmin (96, getWidth() / 3); }
    juce::Point<int> hover { -1, -1 };
    uint64_t lastHash = 0;
};

// Record and stop with the time and size, the last recordings, and Save replay.
class SoundboardBrowser;

class SoundboardBrowserPanel : public SidebarPanel
{
public:
    SoundboardBrowserPanel (MixerEngine&, SidebarHooks&);
    ~SoundboardBrowserPanel() override;
    int preferredHeight (int width) const override;
    void resized() override;
private:
    void timerCallback() override {}
    std::unique_ptr<SoundboardBrowser> browser;
};

class RecorderPanel : public SidebarPanel
{
public:
    RecorderPanel (MixerEngine&, SidebarHooks&);
    int preferredHeight (int) const override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    void rescan();
    juce::TextEditor markerName;
    juce::TextButton markerButton { "Mark" };
    juce::TextButton recordButton { "Record" }, replayButton { "Save replay" }, folderButton { "Open folder" };
    juce::Array<juce::File> recent;
    juce::String sizeText;
    juce::Rectangle<int> statusArea, listArea;
    int ticks = 0;
};

// Short-term and integrated loudness of one bus, its last hour, and a reset.
class LoudnessPanel : public SidebarPanel
{
public:
    LoudnessPanel (MixerEngine&, SidebarHooks&);
    int preferredHeight (int) const override { return 22 + 6 + 44 + 6 + 90 + 6 + 26; }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void fillBuses();
    juce::ComboBox busBox;
    juce::TextButton resetButton { "Reset integrated" };
    juce::Rectangle<int> numbersArea, graphArea;
    int bus = 0;
    juce::String lastBuses;
};

// Each mic's level, and "Check": record 5 s of it and play it back on the monitor bus.
class MicCheckPanel : public SidebarPanel
{
public:
    MicCheckPanel (MixerEngine&, SidebarHooks&);
    ~MicCheckPanel() override;
    int preferredHeight (int) const override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    std::vector<int> mics() const;
    void start (int strip);
    void finish();
    juce::OwnedArray<juce::TextButton> buttons;
    std::vector<int> shownMics;
    std::vector<float> levels;
    int checking = -1;    // strip being recorded
    int playing = -1;     // strip whose check is playing back
    juce::String message;
    juce::File checkFile;
};

// Apps making sound now, each with "Give it a strip" (or which strip has it).
class AppsPanel : public SidebarPanel
{
public:
    AppsPanel (MixerEngine&, SidebarHooks&);
    int preferredHeight (int) const override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void rescan();
    struct Row { juce::String exe; bool playing = false; int strip = -1; };
    std::vector<Row> rows;
    juce::OwnedArray<juce::TextButton> buttons;
    int ticks = 0;
};

// Free text kept with the session: show notes, segment times.
class NotesPanel : public SidebarPanel
{
public:
    NotesPanel (MixerEngine&, SidebarHooks&);
    int preferredHeight (int) const override { return 150; }
    void resized() override { editor.setBounds (getLocalBounds()); }
    void reload();   // after a session load

private:
    void timerCallback() override;
    juce::TextEditor editor;
};

// Your global hotkeys and what each does, lit while it is on (a muted strip, the scene in use).
class HotkeysPanelSide : public SidebarPanel
{
public:
    HotkeysPanelSide (MixerEngine&, SidebarHooks&, GlobalHotkeys&);
    int preferredHeight (int) const override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    bool isOn (const GlobalHotkeys::Binding&) const;
    GlobalHotkeys& hotkeys;
    juce::TextButton editButton { "Edit hotkeys..." };
    std::vector<GlobalHotkeys::Binding> shown;
};
