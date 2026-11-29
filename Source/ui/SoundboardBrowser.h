#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "creator/MyinstantsClient.h"
#include <atomic>
#include <cstdint>
#include <vector>

// Browse, search, audition, and download sounds or whole soundboard pages from Myinstants
// (or from the local SoundboardCache folder) directly into OpenMix's 32 soundboard pads.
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

    void paint (juce::Graphics&) override;
    void resized() override;
    void lookAndFeelChanged() override;

private:
    class RowComponent;
    class WorkerThread;
    enum class JobKind { FetchUrl, DownloadPreview, DownloadForPad, DownloadFillPage };

    // ListBoxModel
    int getNumRows() override { return (int) sounds.size(); }
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    juce::Component* refreshComponentForRow (int row, bool selected, juce::Component* existing) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;

    void timerCallback() override;

    void triggerFeedOrSearch (int newPage);
    void loadLocalCacheFeed();
    void startPreview (int row);
    void loadSoundToPad (int row, int explicitPad = -1);
    void fillEmptyPadsOnSelectedPage();
    void showRowMenu (int row, juce::Component* anchor);
    void deleteFromCache (int row);

    int resolveTargetPadForLoad (int explicitPad) const;
    int selectedPageIndex() const;
    void applyLoadedFileToPad (int pad, const juce::File& file, const MyinstantsSound& sound);
    void setStatus (const juce::String& text, bool isError = false);
    void updatePaginationControls();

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

    juce::ComboBox feedBox;
    juce::TextEditor searchEdit;
    juce::TextButton searchButton { "Search" };

    juce::ComboBox pageBox;
    juce::ComboBox targetPadBox;
    juce::TextButton fillPageButton { "Fill empty" };

    juce::ListBox list { "Myinstants sounds", this };

    juce::TextButton prevPageButton { "< Prev" };
    juce::Label pageLabel;
    juce::TextButton nextPageButton { "Next >" };
    juce::TextButton stopPreviewButton { "Stop preview" };
    juce::TextButton cacheFolderButton { "Cache folder" };

    std::vector<MyinstantsSound> sounds;
    int currentPage = 1;
    bool hasNextPage = false;
    bool usingSearchOrUrl = false;
    bool isDirectAudioResult = false;
    int previewingRow = -1;
    juce::String statusText;
    bool statusIsError = false;
    bool busy = false;

    std::atomic<std::uint64_t> jobGeneration { 0 };
    std::atomic<bool> cancelFlag { false };
    std::unique_ptr<WorkerThread> worker;

    juce::Rectangle<int> listFrame, statusArea, targetLegend, pageLegend;
};
