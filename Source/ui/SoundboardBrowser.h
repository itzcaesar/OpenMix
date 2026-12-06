#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "creator/MyinstantsClient.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

// Browse, search, audition, and download sounds or whole soundboard pages from Myinstants
// (or from the local SoundboardCache folder / disk files) directly into OpenMix's 32 pads.
class SoundboardBrowser : public juce::Component,
                          private juce::ListBoxModel,
                          private juce::Timer
{
public:
    SoundboardBrowser (MixerEngine& engine,
                       int initialTargetPad = -1,
                       int initialPage = 0,
                       std::function<void()> onBoardChanged = {});
    ~SoundboardBrowser() override;

    void setTargetPad (int targetPad, int page);
    void refreshTargetPads();
    void setEmbeddedMode (bool embedded, std::function<void()> onPopOut = {});

    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    class RowComponent;
    class PadTargetSlot;
    class WorkerThread;
    enum class JobKind { FetchUrl, DownloadPreview, DownloadForPad, DownloadFillPage };

    // ListBoxModel
    int getNumRows() override { return (int) sounds.size(); }
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    juce::Component* refreshComponentForRow (int row, bool selected, juce::Component* existing) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;

    void visibilityChanged() override;
    void timerCallback() override;

    void selectFeedByIndex (int feedIndex);
    void selectLocalCacheFeed();
    void syncFeedUiSelection();
    void selectPage (int pageIndex);
    void selectExplicitTargetPad (int padIndex);   // -1 = Auto (next empty)

    void triggerFeedOrSearch (int newPage);
    void loadLocalCacheFeed();
    void applyLocalFilter();
    void startPreview (int row);
    void loadSoundToPad (int row, int explicitPad = -1);
    void fillEmptyPadsOnSelectedPage();
    void browseLocalAudioFile();
    void showRowMenu (int row, juce::Component* anchor);
    void showPadSlotMenu (int padIndex, juce::Component* anchor);
    void deleteFromCache (int row);

    int resolveTargetPadForLoad (int explicitPad) const;
    int countEmptyPadsOnSelectedPage() const;
    int selectedPageIndex() const noexcept { return activePage; }
    void applyLoadedFileToPad (int pad, const juce::File& file, const juce::String& title, bool hasColour, juce::uint32 colourArgb);
    void setStatus (const juce::String& text, bool isError = false);
    void updatePaginationControls();
    void updateTargetUi();

    void startFetchJob (const juce::String& url,
                        const juce::String& description,
                        int targetPage,
                        int rollbackPage,
                        bool fromSearchInput);
    void startDownloadJob (JobKind kind, const MyinstantsSound& sound, int row, int targetPad);
    void startBatchFillJob (std::vector<MyinstantsSound> items, std::vector<int> targetPads);
    void cancelActiveJob();

    MixerEngine& engine;
    Soundboard& board;
    juce::File cacheDir;
    std::function<void()> onBoardChanged;

    // Search & quick feed navigation
    juce::TextEditor searchEdit;
    juce::TextButton clearSearchButton { "Clear" };
    juce::TextButton searchButton { "Search" };
    juce::TextButton localFileButton { "Local file..." };
    juce::TextButton cacheFolderButton { "Cache folder" };
    juce::TextButton popOutButton { "Pop out" };

    static constexpr int kQuickFeedCount = 7;   // Trending, Best, Memes, Games, SFX, Anime, Local Cache
    std::array<juce::TextButton, kQuickFeedCount> quickFeedBtns;
    juce::ComboBox sourceBox;
    juce::ComboBox feedBox;
    MyinstantsClient::Source activeSource = MyinstantsClient::Source::Myinstants;
    bool embeddedMode = false;
    bool initialFetchDone = false;
    std::function<void()> onPopOutCallback;

    // Visual 8-slot page & pad target dock
    std::array<juce::TextButton, 4> pageButtons;
    juce::TextButton autoTargetBtn { "Auto next empty" };
    juce::TextButton fillPageButton { "Fill empty" };
    std::array<std::unique_ptr<PadTargetSlot>, Soundboard::padsPerPage> padSlots;

    juce::ListBox list { "Myinstants sounds", this };

    // Bottom transport & status
    juce::TextButton prevPageButton { "< Prev" };
    juce::Label pageLabel;
    juce::TextButton nextPageButton { "Next >" };
    juce::TextButton stopPreviewButton { "Stop preview" };
    juce::TextButton cancelJobButton { "Cancel" };

    std::vector<MyinstantsSound> sounds;
    std::vector<MyinstantsSound> allLocalCachedSounds;
    int currentPage = 1;
    bool hasNextPage = false;
    bool usingSearchOrUrl = false;
    bool isDirectAudioResult = false;
    int activePage = 0;
    int explicitTargetPad = -1;   // -1 = Auto (next empty on activePage)
    int previewingRow = -1;
    int activeDownloadRow = -1;
    float busyPhase = 0.0f;
    float batchProgress = -1.0f;   // 0..1 during Fill empty, < 0 when indeterminate/idle
    juce::String statusText;
    bool statusIsError = false;
    bool busy = false;

    std::atomic<std::uint64_t> jobGeneration { 0 };
    std::atomic<bool> cancelFlag { false };
    std::unique_ptr<WorkerThread> worker;
    std::unique_ptr<juce::FileChooser> fileChooser;

    juce::Rectangle<int> targetCardRect, targetCardLegend;
    juce::Rectangle<int> listFrame, statusArea;
};
