#pragma once

#include <JuceHeader.h>
#include <future>
#include "app/MixHistory.h"
#include "engine/MixerEngine.h"
#include "ui/StripView.h"
#include "ui/BusView.h"
#include "ui/SoundboardPanel.h"
#include "ui/Theme.h"
#include "app/RemoteServer.h"
#include "app/UpdateChecker.h"
#include "app/GlobalHotkeys.h"
#include "ui/SettingsPanel.h"
#include "ui/FloatingMeters.h"
#include "ui/SideBar.h"
#include "ui/SidebarPanels.h"
#include "ui/MediaPlayerPanel.h"
#include "ui/CommandPalette.h"
#include "creator/ObsClient.h"
#include "creator/WindowsMediaKeys.h"

// The console: input strips on the left, the master section (buses) on the right.
// The bus row is split into two visual groups -- HARDWARE (slots 0-2) and VIRTUAL
// (slots 3-5) -- with a divider between them when both groups have active buses.
// Grouping is slot-based, never name-based, so a renamed bus stays in its group.
class ConsoleContent : public juce::Component
{
public:
    explicit ConsoleContent (MixerEngine&);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override { StripView::clearSelection(); }   // click the desk to deselect

    // Shows active strips/buses only; call after adding or removing one.
    void relayout();
    int spillGroup = 0;
    bool animateLayout = false;   // set by relayout(): moved columns slide instead of jumping
    void place (juce::Component&, juce::Rectangle<int>);   // > 0: only that fader group's strips are shown (Mixer > Spill a fader group)

    // The Mixer menu's "Add strip" / "Add bus" (same as the + buttons).
    void addStrip()  { addStripButton.triggerClick(); }
    void addBus()    { showAddBusMenu(); }
    std::function<void()> onSizeChanged;   // the minimum width changed (MainComponent resizes)

    int requiredBayTop() const;
    int minimumWidth() const;
    int minimumHeight() const;

    std::array<std::unique_ptr<StripView>, kNumStrips> strips;
    std::array<std::unique_ptr<BusView>, kNumBuses> buses;
    SoundboardPanel soundboard;

private:
    void showAddBusMenu();
    void askBusName (bool virtualGroup);   // group first, then a custom name, then the next free slot
    static int groupGap() { return 12; }   // gap + divider between the bus groups

    MixerEngine& engine;
    juce::TextButton addStripButton { "+" }, addBusButton { "+" };
    juce::Rectangle<int> virtualStripLegend, inputsLegend, outputsLegend, hardwareLegend, virtualLegend;
    int inputGroupDividerX = 0, dividerX = 0, groupDividerX = 0, groupDividerTop = 0, groupDividerBottom = 0, deskBottom = 0;
};

// The bottom status bar: engine LIVE pill, CPU load bar, recording/scan/lock badges, transient
// toast notes, and clickable remote-service chips (Web, OBS) next to the audio device capsule.
class StatusBar : public juce::Component, public juce::SettableTooltipClient
{
public:
    enum class ServiceState { Running, Standby, Error };

    struct Service
    {
        juce::String id;       // "Phone", "OBS"
        juce::String label;    // "Web", "OBS"
        juce::String detail;   // ":9000", ":8080", "Standby", device name
        ServiceState state = ServiceState::Standby;
    };

    struct Telemetry
    {
        bool live = false;
        bool locked = false;
        int cpuPercent = 0;
        juce::String recBadge;    // e.g. "REC 01:24"
        juce::String scanBadge;   // e.g. "Scan 12/48"
        juce::String deviceBadge; // e.g. "Mic unplugged", red and clickable (restarts the engine)
        juce::String noteText;    // transient toast message
    };

    StatusBar() = default;
    void setTelemetry (const Telemetry& t);
    void setServices (std::vector<Service> s);
    void setReservedRight (int w) { if (reservedRight != w) { reservedRight = w; repaint(); } }

    std::function<void()> onEngineClicked, onCpuClicked;
    std::function<void()> onLockClicked;
    std::function<void()> onDeviceClicked;
    std::function<void (const juce::String& id, juce::Rectangle<int> chipBounds)> onServiceClicked;

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    int hitTestService (juce::Point<int>) const;
    Telemetry telemetry;
    std::vector<Service> services;
    std::vector<juce::Rectangle<int>> serviceBounds;
    juce::Rectangle<int> livePillBounds, cpuPillBounds, lockPillBounds, devicePillBounds;
    int hoveredService = -1;
    bool hoverLive = false, hoverCpu = false, hoverLock = false, hoverDevice = false;
    int reservedRight = 0;
};

// A note above the status bar with an Undo button, for a few seconds after a change that
// is easy to make by mistake (hiding a section, removing a strip, routing by drag and drop).
class DeskToast : public juce::Component, private juce::Timer
{
public:
    DeskToast();
    void show (const juce::String& text, std::function<void()> action, juce::Point<int> bottomCentre,
               const juce::String& actionLabel = "Undo", bool deviceNotice = false);
    void showDeviceNotice (bool missing, std::function<void()> openSettings, juce::Point<int> bottomCentre);
    bool showingDropouts() const { return isVisible() && undoButton.getButtonText() == "View events"; }
    void updateMessage (const juce::String&, juce::Point<int>);
    bool hasUndo() const { return isVisible() && undoFn && undoButton.getButtonText() == "Undo"; }
    void dismissDeviceNotice() { if (isDeviceNotice) timerCallback(); }
    void positionAbove (juce::Point<int> bottomCentre);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override { stopTimer(); setVisible (false); undoFn = nullptr; isDeviceNotice = false; }
    juce::String original;
    int repeats = 0;
    bool isDeviceNotice = false;
    int actionWidth = 0;
    juce::String text;
    std::function<void()> undoFn;
    juce::TextButton undoButton { "Undo" };
};

// The value of a knob or fader beside the mouse while it is dragged.
class ValueBubble : public juce::Component
{
public:
    ValueBubble() { setInterceptsMouseClicks (false, false); }
    void show (const juce::String& value, juce::Point<int> at);
    void paint (juce::Graphics&) override;

private:
    juce::String value;
};

// Interactive audio device capsule on the right side of the bottom status bar; opens Audio settings.
class StatusDisplay : public juce::Button
{
public:
    struct State
    {
        bool active = false;
        juce::String driverBadge;   // "ASIO", "WASAPI", etc.
        juce::String deviceName;
        juce::String rateAndBuf;    // "48.0 kHz · 480"
        juce::String latency;       // "20.0 ms"
        int dropouts = 0;
    };

    StatusDisplay();
    void setAudioState (const State& s);
    int idealWidth (int maxWidth) const;
    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    State audio;
};

// Window buttons in the header: minimise, maximise / restore, close. Drawn by
// OpenMixLookAndFeel::drawWindowButton, the same as every dialog's title-bar buttons.
class WindowDot : public juce::Button
{
public:
    enum Kind { minimise, maximise, close };
    explicit WindowDot (Kind k);
    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;
    void setMaximised (bool m) { if (m != maximised) { maximised = m; repaint(); } }   // restore glyph

private:
    Kind kind;
    bool maximised = false;
};

class MainComponent : public juce::Component,
                      private juce::FocusChangeListener,
                      private juce::ChangeListener,
                      private juce::Timer
{
public:
    MainComponent();
    ~MainComponent() override;
    void audioResumed();
    void restoreWorkspace();
    void saveWorkspace();

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool isKeyDown) override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void showAudioSettings();
    void showSettings (SettingsPanel::Tab initialTab = SettingsPanel::Tab::General);
    void toggleTheme();
    void applyTheme();
    void updateStatus();
    void toggleRecording();
    bool addRecordingMarker (const juce::String& label = {}, RemoteServer::ReplayResult done = {});
    void startRecording();
    void showRecordMenu();
    void saveReplay (RemoteServer::ReplayResult done = {});
    void applyReplaySettings();
    void setSoundboardShown (bool);
    void setSidebarShown (bool shown, bool animate = true);
    SideBar sidebar;
    SidebarHooks sidebarHooks;
    std::vector<std::unique_ptr<SidebarPanel>> sidebarPanels;
    void moveScene (int from, int to);
    void giveAppAStrip (const juce::String& exe);
    std::unique_ptr<juce::OpenGLContext> gl;   // GPU rendering (Setup > GPU rendering)
    void setGpuRendering (bool on);
    void parentHierarchyChanged() override;
    void reportDropouts (const MixerEngine::DropoutReport&);
    struct RecentAlert { juce::String key, source; juce::uint32 time; int count; bool pending, shown = false; };
    std::vector<RecentAlert> recentAlerts;
    bool deskVisible = false;
    unsigned alertGeneration = 0;
    juce::uint32 resumedAt = 0;
    void audioWarning (const juce::String&, const juce::String&, std::function<void()>);
    bool wakePending = false, restoreHealth = false, restoredSafely = true;
    bool stepStripSelection (int direction);   // keyboard mixing: Left / Right
    bool forSelectedStrips (const std::function<void (ChannelStrip&)>&);
    SidebarFrame sidebarView;   // tabbed container (Soundboard + utilities on Tab 0, Media Player on Tab 1)
    std::unique_ptr<MediaPlayerPanel> mediaPanel;
    std::unique_ptr<MiniNowPlayingBar> miniMediaBar;
    bool sidebarPinned = false;   // shown by hand on a window too narrow for it (the desk scrolls)
    juce::String computeReplayStemSignature() const;
    juce::String lastRecordingLoss;
    juce::String lastReplayStemSignature;
    void applyRemote();   // Phone / WebSocket remote, from AppSettings
    void applyObs();
    void applyMediaKeys();
    void handleMediaTransport (WindowsMediaKeys::Command);
    void showCommandPalette();
    void hideCommandPalette();
    void showNote (const juce::String&);
    // Next to an ASIO (or exclusive) main device, a bus on a Windows output in shared mode plays tens of ms
    // late: offer exclusive mode once per device instead of leaving it to the menu.
    void offerExclusiveOutput();
    juce::StringArray exclusiveOffered;   // devices asked about this run
    void showShortcuts();
    void showSetupWizard();
    void showFirstRunHints (int step = 0);
    juce::Component::SafePointer<juce::DialogWindow> setupWizardWindow;
    DeskToast toast;
    ValueBubble bubble;
    juce::BubbleMessageComponent hint;
    void updateRecordButton();

    // Scenes and hotkeys
    void showSceneMenu();
    void recallScene (int index);
    void saveScene (int index);          // -1 = as a new scene (asks for a name)
    void renameScene (int index);
    void deleteScene (int index);
    void updateSceneButton();
    void handleHotkey (const GlobalHotkeys::Binding&, bool down);
    void showHotkeys();
    void offerIsolationRepair();
    void showRouting();
    void showAudioHealth();
    void runPreflight();
    void showFaderGroups();   // the DCA window: one master fader + mute per link group
    void saveLayout();        // View > Desk layouts
    void loadLayout (const juce::File&);
    void showSoundboardBrowser (int targetPad = -1, int page = 0);
    void showPhoneRemote (juce::Component* anchor = nullptr);
    void showUpdateDialog();
    void undoMix (bool redo);
    void restartAudioEngine (bool fromUser);
    void restartApp();
    void loadSettings();
    void loadSessionFile (const juce::File&, const juce::String& what);   // asks, then restarts to load it
    void saveSettings();
    void exportRigBundle();
    void importRigBundle();
    void resetSettings();
    void chooseStartupSettings();
    void checkAutoSceneSwitch();
    void chooseSceneAutoApp (int sceneIndex);
    void applyLock();
    void globalFocusChanged (juce::Component*) override;   // Lock controls: keeps focus off the desk
    bool reportedCallbackStall = false;
    juce::String lastDeviceList;   // auto restart (all devices): Windows' device list last time
    juce::String lastForegroundExe;
    std::unique_ptr<juce::FileChooser> settingsChooser;
    std::array<int, kNumStrips> silentTicks {};   // timer ticks each hardware input has been digitally silent
    juce::String captureMixText (const juce::Array<int>& fullStrips = {});
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    juce::DocumentWindow* window() const { return dynamic_cast<juce::DocumentWindow*> (getTopLevelComponent()); }
    void toggleMaximised();
    void showMixerMenu();
    void showViewMenu();
    void showSetupMenu();
    void stepScene (int delta);
    juce::StringArray stripNames() const;
    juce::StringArray sceneNames() const;

    // Declared first so it is destroyed last (after plugin editor windows).
    MixerEngine engine;

    juce::TooltipWindow tooltips { this, 600 };
    StatusDisplay statusDisplay;
    StatusBar statusBar;
    StripKey talkButton { "Talk" };   // talkback while held; shown once a talkback mic is picked
    StripKey recordButton { "Record" };
    MenuDotsButton recordMenuButton;
    juce::TextButton replayButton { "Save replay" };
    StripKey soundboardButton { "Soundboard" };
    StripKey foldButton { "Fold" };   // desk-wide fold mode
    void setDeskFolded (bool);
    void setSpillGroup (int group);   // 0 = every strip
    ChipButton sceneButton;
    juce::TextButton scenePrevButton { "<" }, sceneNextButton { ">" }, sceneStoreButton { "Store" }, sceneNewButton { "New" };
    juce::TextButton mixerMenuButton { "Mixer" }, viewMenuButton { "View" }, setupMenuButton { "Setup" };
    juce::TextButton updateButton;
    WindowDot minimiseDot { WindowDot::minimise }, maximiseDot { WindowDot::maximise }, closeDot { WindowDot::close };
    juce::ComponentDragger windowDragger;
    bool draggingWindow = false;
    juce::Rectangle<int> restoreBounds;   // set while maximised: the size to go back to
    GlobalHotkeys hotkeys;
    RemoteServer remoteServer { engine };
    ObsClient obsClient;
    WindowsMediaKeys mediaKeys;
    std::unique_ptr<CommandPalette> commandPalette;
    bool dmcaBeforeObsStream = false;
    bool obsStreamOverrodeDmca = false;
    juce::uint32 lastMediaKeyMs = 0;
    juce::String lastSmtcTrackId;
    bool lastSmtcPlaying = false;
    UpdateChecker updater;
    UpdateReleaseInfo latestUpdate;
    juce::Component::SafePointer<juce::DialogWindow> updateWindow;
    std::unique_ptr<juce::DialogWindow> healthWindow;
    juce::Component::SafePointer<juce::Component> settingsPanelRef;
    juce::Component::SafePointer<juce::Component> routingPanelRef, faderGroupsPanelRef;
    std::unique_ptr<FloatingMetersWindow> miniWindow, metersWindow;   // View > Mini window / Big meters
    void setFloatingShown (FloatingMetersView::Kind, bool show);
    juce::String note;
    juce::uint32 noteUntilMs = 0;
    int lastExternalChanges = 0;
    juce::StringArray lostDevices;   // strip / bus devices that dropped out, for the status bar badge
    bool talkHeld = false;
    // Scene fade: faders and send levels glide from where they were to the recalled scene.
    struct Glide { std::atomic<float>* value; float from, to; };
    std::vector<Glide> sceneGlide;
    juce::uint32 sceneGlideStart = 0, sceneGlideMs = 0;
    void stepSceneGlide();
    MixHistory history;
    juce::Viewport consoleView;
    std::unique_ptr<ConsoleContent> console;
    juce::Component::SafePointer<juce::DialogWindow> soundboardBrowserWindow;

    juce::StringArray statusSegments;
    juce::Rectangle<int> headerArea;
    int transportDividerX = 0;
    enum class AudioNotice { none, missing, split };
    AudioNotice shownAudioNotice = AudioNotice::none;
    int ticks = 0;
    uint64_t lastMixHash = 0;
    bool hasMixHash = false;
    std::atomic<bool> deviceScanInFlight { false };
    std::future<AppPlaybackSnapshot> playbackScan;
    bool playbackScanExpired = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
