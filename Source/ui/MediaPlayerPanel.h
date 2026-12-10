#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

// Embedded Media Player workspace for Sidebar Tab 2 ("Media Player"), plus pop-out
// Cinema window and non-destructive Video + Audio Trim / Sections editor.
class MediaPlayerPanel : public juce::Component,
                         public juce::FileDragAndDropTarget,
                         private juce::Timer
{
public:
    explicit MediaPlayerPanel (MixerEngine&);
    ~MediaPlayerPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

    void refresh();
    void openCinemaWindow();
    void openTrimEditor (const juce::String& trackId = {});
    bool isCinemaOpen() const noexcept { return cinemaWindow != nullptr; }

    std::function<void()> onChanged;
    std::function<void()> onSoundboardModified;

private:
    class TrackListModel;
    class DraggableTrackList;
    class MiniWaveform;
    class EditorContent;
    class EditorWindow;
    class CinemaContent;
    class CinemaWindow;

    void timerCallback() override;
    void rebuildPlaylistMenu();
    void rebuildDuckMenu();
    int playlistIndexForRow (int row) const;
    void showPlaylistActionsMenu();
    void showPreviewOptionsMenu();
    void showTrackContextMenu (const MediaPlayer::Track& track, int rowIndex);
    void promptAddFiles();
    void promptAddFolder();
    void promptAddUrl();
    void promptNewPlaylist();
    void updateStageAspect();
    juce::Rectangle<int> getStageResizeZone() const noexcept;

    MixerEngine& engine;
    MediaPlayer& player;

    bool stageCollapsed = false;
    bool stageHovered = false;
    bool stageResizeHovered = false;
    bool draggingStageResize = false;
    int stageResizeDragStartY = 0;
    int stageResizeStartH = 0;
    bool viewingQueue = false;
    bool hadActiveTrackForLayout = false;
    std::array<bool, 4> cueRightClickSuppress { false, false, false, false };
    int mixDividerY = 0, libDividerY = 0;
    juce::Rectangle<int> stageBounds, titleArea, metaArea, stageOverlayBounds, cuesLegend;
    juce::uint64 seenChangeCounter = 0;
    juce::uint32 lastRefreshMs = 0;
    juce::StringArray playlistMenuSig, duckMenuSig;   // skip ComboBox rebuilds when nothing changed
    juce::uint64 seenVideoSeq = 0;
    juce::String lastVideoTrackId;

    // Transport & stage buttons.
    juce::TextButton previewQualityBtn { "Auto" };
    juce::TextButton popOutButton { "Cinema" };
    juce::TextButton collapseStageButton { "Hide" };
    juce::TextButton shuffleButton { "Shuffle" };
    juce::TextButton prevButton { "<|" };
    juce::TextButton playPauseButton { "Play" };
    juce::TextButton nextButton { "|>" };
    juce::TextButton repeatButton { "Rep: Off" };
    juce::TextButton editTrackButton { "Trim" };
    juce::TextButton likeButton { "Fav" };
    std::array<juce::TextButton, 4> cueButtons;

    std::unique_ptr<MiniWaveform> miniWave;

    // Mixer routing, level & ducking.
    DbSlider volume { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    LevelMeter meter;
    juce::TextButton dmcaButton { "DMCA Safe" };
    juce::TextButton lufsButton { "LUFS" };
    juce::TextButton xfadeButton { "Xfade 3s" };
    juce::ComboBox duckCombo;
    juce::TextButton duckAmountBtn { "-12 dB" };
    std::array<StripKey, kNumBuses> sendButtons;
    juce::Rectangle<int> sendsLegend, duckLegend;

    // Playlist, search, queue toggle & scrollbar-free track list.
    juce::ComboBox playlistCombo;
    juce::TextButton addFilesBtn { "+ Add" };
    juce::TextButton addUrlBtn { "+ URL" };
    juce::TextButton playlistMenuBtn { "..." };
    juce::TextEditor searchEdit;
    juce::TextButton tracksTabBtn { "Playlist" };
    juce::TextButton queueTabBtn { "Queue" };
    juce::TextButton clearQueueBtn { "Clear" };

    std::unique_ptr<TrackListModel> listModel;
    std::unique_ptr<DraggableTrackList> trackListPtr;
    juce::Rectangle<int> listFrame;

    std::unique_ptr<juce::FileChooser> fileChooser;
    std::unique_ptr<EditorWindow> editorWindow;
    std::unique_ptr<CinemaWindow> cinemaWindow;
};

// Compact persistent bar shown at the bottom of Sidebar Tab 1 when Media Player is active/loaded.
class MiniNowPlayingBar : public juce::Component, private juce::Timer
{
public:
    explicit MiniNowPlayingBar (MixerEngine&, std::function<void()> switchToMediaTab);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    void timerCallback() override;

    MixerEngine& engine;
    std::function<void()> onActivateMedia;
    juce::TextButton playBtn { "Play" };
    juce::TextButton nextBtn { "|>" };
    juce::Rectangle<int> thumbArea, textArea;
    bool wasPlaying = false;
    juce::String lastTitle;
};
