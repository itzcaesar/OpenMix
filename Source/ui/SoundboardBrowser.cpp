#include "ui/SoundboardBrowser.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <cmath>

namespace
{
    constexpr int kFeedIdBase = 1;
    constexpr int kLocalCacheFeedId = 100;
    constexpr int kTargetNextEmptyId = 1;
    constexpr int kTargetPadIdBase = 100;

    // Matches the 8 pad accent colours in SoundboardPanel.cpp.
    constexpr juce::uint32 kPadAccents[] {
        0xfff0a23b, 0xffe5484d, 0xff3ec46d, 0xff5b9ef0,
        0xffefb3c6, 0xfff3d36b, 0xffa7d7a0, 0xff8f8f9a
    };

    const char* const kPageNames[] { "A", "B", "C", "D" };

    int nearestPadColourIndex (juce::uint32 argb)
    {
        const juce::Colour src (argb);
        int best = -1;
        double bestDist = 1.0e12;
        for (int i = 0; i < (int) std::size (kPadAccents); ++i)
        {
            const juce::Colour dst (kPadAccents[i]);
            const double dr = (double) src.getRed()   - (double) dst.getRed();
            const double dg = (double) src.getGreen() - (double) dst.getGreen();
            const double db = (double) src.getBlue()  - (double) dst.getBlue();
            const double d = dr * dr + dg * dg + db * db;
            if (d < bestDist)
            {
                bestDist = d;
                best = i;
            }
        }
        return best;
    }

    int padSlotLoadedWith (const Soundboard& board, const juce::File& cachedFile, const juce::String& audioUrl)
    {
        for (int p = 0; p < Soundboard::numPads; ++p)
        {
            const auto f = board.getPadInfo (p).file;
            if (f.isEmpty())
                continue;
            if (cachedFile != juce::File() && juce::File (f) == cachedFile)
                return p;
            if (juce::File::isAbsolutePath (audioUrl) && juce::File (f) == juce::File (audioUrl))
                return p;
        }
        return -1;
    }
}

//==============================================================================
// Background worker: executes one job at a time (fetch list, download sound, or batch-fill a page).
class SoundboardBrowser::WorkerThread : public juce::Thread
{
public:
    struct Job
    {
        std::uint64_t generation = 0;
        JobKind kind = JobKind::FetchUrl;
        juce::String url;
        juce::String description;
        std::vector<MyinstantsSound> items;
        std::vector<int> targetPads;
        int row = -1;
        int targetPad = -1;
        int targetPage = 1;
        int rollbackPage = 1;
        bool fromSearchInput = false;
    };

    WorkerThread (SoundboardBrowser& owner_, juce::File cacheDir_, std::atomic<std::uint64_t>& gen_, std::atomic<bool>& cancel_)
        : juce::Thread ("OpenMix Myinstants"),
          owner (owner_),
          cacheDir (std::move (cacheDir_)),
          currentGen (gen_),
          cancelFlag (cancel_)
    {
        startThread (juce::Thread::Priority::normal);
    }

    ~WorkerThread() override
    {
        cancelFlag.store (true, std::memory_order_release);
        signalThreadShouldExit();
        wake.signal();
        stopThread (5000);
    }

    void submit (Job job)
    {
        {
            const juce::ScopedLock sl (lock);
            pendingJob = std::move (job);
            hasPending = true;
        }
        wake.signal();
    }

private:
    bool isStale (std::uint64_t gen) const noexcept
    {
        return threadShouldExit() || cancelFlag.load (std::memory_order_acquire)
            || gen != currentGen.load (std::memory_order_acquire);
    }

    void run() override
    {
        while (! threadShouldExit())
        {
            wake.wait (500);
            if (threadShouldExit())
                break;

            Job job;
            {
                const juce::ScopedLock sl (lock);
                if (! hasPending)
                    continue;
                job = std::move (pendingJob);
                hasPending = false;
            }

            if (isStale (job.generation))
                continue;

            juce::Component::SafePointer<SoundboardBrowser> safe (&owner);

            if (job.kind == JobKind::FetchUrl)
            {
                std::vector<MyinstantsSound> results;
                juce::String error;
                int httpStatus = 0;
                const bool ok = MyinstantsClient::fetchSoundsFromUrl (job.url, results, error, &cancelFlag, &httpStatus);
                if (isStale (job.generation))
                    continue;

                juce::MessageManager::callAsync ([safe, gen = job.generation, ok, httpStatus,
                                                  results = std::move (results), error,
                                                  url = job.url, desc = job.description,
                                                  targetPage = job.targetPage,
                                                  rollbackPage = job.rollbackPage,
                                                  fromSearchInput = job.fromSearchInput]() mutable
                {
                    if (safe == nullptr || gen != safe->jobGeneration.load (std::memory_order_acquire))
                        return;
                    safe->busy = false;
                    const bool isInstantHeroUrl = url.containsIgnoreCase ("/en/instant/");
                    if (! ok)
                    {
                        if (httpStatus == 404 && targetPage > 1 && ! safe->sounds.empty())
                        {
                            safe->currentPage = rollbackPage;
                            safe->hasNextPage = false;
                            safe->setStatus ("Reached the last page (Page " + juce::String (safe->currentPage) + ").");
                            safe->updatePaginationControls();
                            return;
                        }

                        safe->sounds.clear();
                        safe->list.updateContent();
                        safe->currentPage = 1;
                        safe->hasNextPage = false;
                        if (httpStatus == 404 && fromSearchInput && url.containsIgnoreCase ("/en/search/"))
                            safe->setStatus ("No sounds found for " + desc + ".");
                        else
                            safe->setStatus (error, true);
                        safe->updatePaginationControls();
                        return;
                    }

                    if (results.empty() && targetPage > 1 && ! safe->sounds.empty())
                    {
                        safe->currentPage = rollbackPage;
                        safe->hasNextPage = false;
                        safe->setStatus ("Reached the last page (Page " + juce::String (safe->currentPage) + ").");
                        safe->updatePaginationControls();
                        return;
                    }

                    safe->currentPage = targetPage;
                    safe->sounds = std::move (results);
                    safe->hasNextPage = ! safe->sounds.empty() && ! isInstantHeroUrl;
                    safe->list.updateContent();
                    safe->list.scrollToEnsureRowIsOnscreen (0);
                    safe->setStatus (safe->sounds.empty()
                        ? "No sounds found for " + desc + "."
                        : juce::String ((int) safe->sounds.size()) + juce::String::fromUTF8 (" sounds \xc2\xb7 ") + desc + juce::String::fromUTF8 (" \xc2\xb7 Page ") + juce::String (safe->currentPage),
                        safe->sounds.empty());
                    safe->updatePaginationControls();
                });
            }
            else if (job.kind == JobKind::DownloadPreview || job.kind == JobKind::DownloadForPad)
            {
                if (job.items.empty())
                    continue;
                const auto sound = job.items[0];
                juce::File file;
                juce::String error;
                const bool ok = MyinstantsClient::downloadSound (sound, cacheDir, file, error, &cancelFlag);
                if (isStale (job.generation))
                    continue;

                juce::MessageManager::callAsync ([safe, gen = job.generation, kind = job.kind,
                                                  ok, file, error, sound, row = job.row, pad = job.targetPad]
                {
                    if (safe == nullptr || gen != safe->jobGeneration.load (std::memory_order_acquire))
                        return;
                    safe->busy = false;
                    if (! ok)
                    {
                        safe->setStatus (error, true);
                        safe->list.repaint();
                        return;
                    }

                    if (kind == JobKind::DownloadPreview)
                    {
                        juce::String playErr;
                        if (safe->board.previewFile (file, playErr))
                        {
                            safe->previewingRow = row;
                            safe->setStatus ("Previewing: " + sound.title);
                        }
                        else
                        {
                            safe->previewingRow = -1;
                            safe->setStatus (playErr, true);
                        }
                        safe->stopPreviewButton.setEnabled (safe->board.isPreviewPlaying());
                        safe->list.repaint();
                    }
                    else
                    {
                        safe->applyLoadedFileToPad (pad, file, sound);
                    }
                });
            }
            else if (job.kind == JobKind::DownloadFillPage)
            {
                const int count = (int) juce::jmin (job.items.size(), job.targetPads.size());
                int loadedCount = 0;
                juce::String lastError;

                for (int i = 0; i < count; ++i)
                {
                    if (isStale (job.generation))
                        break;

                    const auto& sound = job.items[(size_t) i];
                    const int pad = job.targetPads[(size_t) i];

                    juce::MessageManager::callAsync ([safe, gen = job.generation, i, count, sound]
                    {
                        if (safe == nullptr || gen != safe->jobGeneration.load (std::memory_order_acquire))
                            return;
                        safe->setStatus ("Downloading " + juce::String (i + 1) + "/" + juce::String (count) + ": " + sound.title + "...");
                    });

                    juce::File file;
                    juce::String error;
                    if (! MyinstantsClient::downloadSound (sound, cacheDir, file, error, &cancelFlag))
                    {
                        lastError = error;
                        continue;
                    }
                    if (isStale (job.generation))
                        break;

                    ++loadedCount;
                    juce::MessageManager::callAsync ([safe, gen = job.generation, pad, file, sound]
                    {
                        if (safe == nullptr || gen != safe->jobGeneration.load (std::memory_order_acquire))
                            return;
                        safe->applyLoadedFileToPad (pad, file, sound);
                    });
                }

                if (isStale (job.generation))
                    continue;

                juce::MessageManager::callAsync ([safe, gen = job.generation, loadedCount, count, lastError]
                {
                    if (safe == nullptr || gen != safe->jobGeneration.load (std::memory_order_acquire))
                        return;
                    safe->busy = false;
                    if (loadedCount == 0 && lastError.isNotEmpty())
                        safe->setStatus (lastError, true);
                    else
                        safe->setStatus ("Loaded " + juce::String (loadedCount) + " of " + juce::String (count) + " sounds onto page "
                                         + kPageNames[safe->selectedPageIndex()] + ".");
                });
            }
        }
    }

    SoundboardBrowser& owner;
    juce::File cacheDir;
    std::atomic<std::uint64_t>& currentGen;
    std::atomic<bool>& cancelFlag;
    juce::CriticalSection lock;
    juce::WaitableEvent wake;
    Job pendingJob;
    bool hasPending = false;
};

//==============================================================================
class SoundboardBrowser::RowComponent : public juce::Component
{
public:
    explicit RowComponent (SoundboardBrowser& owner_) : owner (owner_)
    {
        makeClickable (previewBtn);
        makeClickable (loadBtn);
        previewBtn.onClick = [this] { owner.startPreview (row); };
        loadBtn.onClick = [this] { owner.loadSoundToPad (row); };
        addAndMakeVisible (previewBtn);
        addAndMakeVisible (loadBtn);
    }

    void update (int rowIndex, bool isSelected)
    {
        row = rowIndex;
        selected = isSelected;
        if (! juce::isPositiveAndBelow (row, (int) owner.sounds.size()))
            return;

        const bool isPreviewing = (owner.previewingRow == row && owner.board.isPreviewPlaying());
        previewBtn.setButtonText (isPreviewing ? "Stop" : "Preview");
        if (isPreviewing)
            previewBtn.getProperties().set ("lamp", "key");
        else
            previewBtn.getProperties().remove ("lamp");
        previewBtn.setToggleState (isPreviewing, juce::dontSendNotification);

        const int targetPad = owner.resolveTargetPadForLoad (-1);
        loadBtn.setButtonText (targetPad >= 0 ? ("+ Pad " + juce::String (targetPad + 1)) : "Pad full");
        loadBtn.setEnabled (targetPad >= 0);

        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            owner.showRowMenu (row, this);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::p();
        if (! juce::isPositiveAndBelow (row, (int) owner.sounds.size()))
            return;

        const auto& s = owner.sounds[(size_t) row];
        auto r = getLocalBounds();
        if (selected)
        {
            g.setColour (t.selBg);
            g.fillRect (r);
        }
        else if (row % 2 == 1)
        {
            g.setColour (t.panel.withAlpha (0.35f));
            g.fillRect (r);
        }

        g.setColour (t.line.withAlpha (0.5f));
        g.fillRect (r.removeFromBottom (1));

        auto inner = r.reduced (8, 4);
        inner.removeFromRight (164);   // reserve space for Preview + Load buttons

        // Myinstants button colour dot
        auto dotArea = inner.removeFromLeft (18);
        const auto dotCol = s.hasColour ? juce::Colour (s.colourArgb) : t.accent;
        g.setColour (dotCol);
        g.fillEllipse (dotArea.withSizeKeepingCentre (10, 10).toFloat());
        g.setColour (t.controlEdge.withAlpha (0.6f));
        g.drawEllipse (dotArea.withSizeKeepingCentre (10, 10).toFloat(), 1.0f);
        inner.removeFromLeft (6);

        const auto cached = MyinstantsClient::cacheFileFor (s, owner.cacheDir);
        const bool isCached = juce::File::isAbsolutePath (s.audioUrl)
                           || (cached.existsAsFile() && cached.getSize() > 128);
        const int loadedPad = padSlotLoadedWith (owner.board, cached, s.audioUrl);

        auto top = inner.removeFromTop (20);
        g.setColour (t.text);
        g.setFont (Theme::ui (13.0f, true));
        g.drawFittedText (s.title, top, juce::Justification::centredLeft, 1, 0.85f);

        juce::String meta;
        if (loadedPad >= 0)
        {
            const int pg = loadedPad / Soundboard::padsPerPage;
            const int slot = loadedPad % Soundboard::padsPerPage + 1;
            meta << "Loaded on Pad " << (loadedPad + 1) << " (" << kPageNames[pg] << slot << ")";
        }
        if (isCached)
        {
            if (meta.isNotEmpty()) meta << juce::String::fromUTF8 (" \xc2\xb7 ");
            meta << "Cached";
        }
        if (s.slug.isNotEmpty())
        {
            if (meta.isNotEmpty()) meta << juce::String::fromUTF8 (" \xc2\xb7 ");
            meta << s.slug;
        }
        if (meta.isEmpty())
            meta = s.audioUrl;

        g.setColour (loadedPad >= 0 ? t.accent : t.textFaint);
        g.setFont (Theme::mono (10.5f));
        g.drawFittedText (meta, inner, juce::Justification::centredLeft, 1, 0.85f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8, 7);
        loadBtn.setBounds (r.removeFromRight (78));
        r.removeFromRight (6);
        previewBtn.setBounds (r.removeFromRight (74));
    }

private:
    SoundboardBrowser& owner;
    int row = 0;
    bool selected = false;
    juce::TextButton previewBtn { "Preview" }, loadBtn { "+ Pad" };
};

//==============================================================================
SoundboardBrowser::SoundboardBrowser (MixerEngine& e,
                                      int initialTargetPad,
                                      int initialPage,
                                      std::function<void()> onChangedCb)
    : engine (e),
      board (e.getSoundboard()),
      cacheDir (MyinstantsClient::getDefaultCacheFolder()),
      onBoardChanged (std::move (onChangedCb))
{
    const auto& feeds = MyinstantsClient::getFeeds();
    for (int i = 0; i < (int) feeds.size(); ++i)
        feedBox.addItem (feeds[(size_t) i].label, kFeedIdBase + i);
    feedBox.addSeparator();
    feedBox.addItem ("Downloaded (Local)", kLocalCacheFeedId);
    feedBox.setSelectedId (kFeedIdBase, juce::dontSendNotification);
    feedBox.setTooltip ("Choose a Myinstants feed/category or your local cached sounds.");
    feedBox.onChange = [this]
    {
        searchEdit.clear();
        usingSearchOrUrl = false;
        triggerFeedOrSearch (1);
    };
    makeClickable (feedBox);
    addAndMakeVisible (feedBox);

    searchEdit.setTextToShowWhenEmpty ("Search Myinstants or paste a myinstants.com / .mp3 URL...", Theme::p().textFaint);
    searchEdit.setTooltip ("Enter a search term, a Myinstants page/soundboard URL, or a direct .mp3 URL.");
    searchEdit.onReturnKey = [this]
    {
        usingSearchOrUrl = searchEdit.getText().trim().isNotEmpty();
        triggerFeedOrSearch (1);
    };
    addAndMakeVisible (searchEdit);

    searchButton.setTooltip ("Search Myinstants or open the pasted URL.");
    searchButton.onClick = [this]
    {
        usingSearchOrUrl = searchEdit.getText().trim().isNotEmpty();
        triggerFeedOrSearch (1);
    };
    makeClickable (searchButton);
    addAndMakeVisible (searchButton);

    for (int p = 0; p < Soundboard::numPads / Soundboard::padsPerPage; ++p)
        pageBox.addItem ("Page " + juce::String (kPageNames[p]), p + 1);
    pageBox.setSelectedId (juce::jlimit (0, 3, initialPage) + 1, juce::dontSendNotification);
    pageBox.setTooltip ("Which soundboard page Next empty and Fill empty target.");
    pageBox.onChange = [this] { refreshTargetPads(); list.repaint(); };
    makeClickable (pageBox);
    addAndMakeVisible (pageBox);

    refreshTargetPads();
    if (juce::isPositiveAndBelow (initialTargetPad, Soundboard::numPads))
        targetPadBox.setSelectedId (kTargetPadIdBase + initialTargetPad, juce::dontSendNotification);
    else
        targetPadBox.setSelectedId (kTargetNextEmptyId, juce::dontSendNotification);
    targetPadBox.setTooltip ("Choose a specific pad or automatically pick the next empty pad on the page.");
    targetPadBox.onChange = [this] { list.updateContent(); };
    makeClickable (targetPadBox);
    addAndMakeVisible (targetPadBox);

    fillPageButton.setTooltip ("Download sounds from the list above to fill every empty pad on the selected page.");
    fillPageButton.onClick = [this] { fillEmptyPadsOnSelectedPage(); };
    makeClickable (fillPageButton);
    addAndMakeVisible (fillPageButton);

    list.setRowHeight (48);
    list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setColour (juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
    addAndMakeVisible (list);

    prevPageButton.setTooltip ("Previous page of results.");
    prevPageButton.onClick = [this] { if (currentPage > 1) triggerFeedOrSearch (currentPage - 1); };
    makeClickable (prevPageButton);
    addAndMakeVisible (prevPageButton);

    pageLabel.setJustificationType (juce::Justification::centred);
    pageLabel.setFont (Theme::mono (11.5f));
    addAndMakeVisible (pageLabel);

    nextPageButton.setTooltip ("Next page of results.");
    nextPageButton.onClick = [this] { triggerFeedOrSearch (currentPage + 1); };
    makeClickable (nextPageButton);
    addAndMakeVisible (nextPageButton);

    stopPreviewButton.setTooltip ("Stop the currently previewing sound.");
    stopPreviewButton.setEnabled (false);
    stopPreviewButton.onClick = [this]
    {
        board.stopPreview();
        previewingRow = -1;
        stopPreviewButton.setEnabled (false);
        list.updateContent();
    };
    makeClickable (stopPreviewButton);
    addAndMakeVisible (stopPreviewButton);

    cacheFolderButton.setTooltip ("Open the folder where downloaded soundboard clips are saved.");
    cacheFolderButton.onClick = [this]
    {
        cacheDir.createDirectory();
        cacheDir.startAsProcess();
    };
    makeClickable (cacheFolderButton);
    addAndMakeVisible (cacheFolderButton);

    worker = std::make_unique<WorkerThread> (*this, cacheDir, jobGeneration, cancelFlag);

    setSize (740, 560);
    triggerFeedOrSearch (1);
    startTimerHz (10);
}

SoundboardBrowser::~SoundboardBrowser()
{
    stopTimer();
    cancelActiveJob();
    worker.reset();
    board.stopPreview();
}

void SoundboardBrowser::setTargetPad (int targetPad, int page)
{
    if (juce::isPositiveAndBelow (page, Soundboard::numPads / Soundboard::padsPerPage))
        pageBox.setSelectedId (page + 1, juce::dontSendNotification);
    refreshTargetPads();
    if (juce::isPositiveAndBelow (targetPad, Soundboard::numPads))
        targetPadBox.setSelectedId (kTargetPadIdBase + targetPad, juce::dontSendNotification);
    else
        targetPadBox.setSelectedId (kTargetNextEmptyId, juce::dontSendNotification);
    list.updateContent();
}

int SoundboardBrowser::selectedPageIndex() const
{
    return juce::jlimit (0, 3, pageBox.getSelectedId() - 1);
}

void SoundboardBrowser::refreshTargetPads()
{
    const int prevId = targetPadBox.getSelectedId();
    targetPadBox.clear (juce::dontSendNotification);

    const int pg = selectedPageIndex();
    targetPadBox.addItem ("Next empty (Page " + juce::String (kPageNames[pg]) + ")", kTargetNextEmptyId);
    targetPadBox.addSeparator();

    for (int p = 0; p < Soundboard::numPads; ++p)
    {
        const auto info = board.getPadInfo (p);
        const int pPage = p / Soundboard::padsPerPage;
        const int pSlot = p % Soundboard::padsPerPage + 1;
        juce::String label = "Pad " + juce::String (p + 1) + " (" + kPageNames[pPage] + juce::String (pSlot) + ") - ";
        label << (info.name.isNotEmpty() ? info.name : "Empty");
        targetPadBox.addItem (label, kTargetPadIdBase + p);
    }

    if (prevId > 0)
        targetPadBox.setSelectedId (prevId, juce::dontSendNotification);
    else
        targetPadBox.setSelectedId (kTargetNextEmptyId, juce::dontSendNotification);
}

int SoundboardBrowser::resolveTargetPadForLoad (int explicitPad) const
{
    if (juce::isPositiveAndBelow (explicitPad, Soundboard::numPads))
        return explicitPad;

    const int id = targetPadBox.getSelectedId();
    if (id >= kTargetPadIdBase)
        return juce::jlimit (0, Soundboard::numPads - 1, id - kTargetPadIdBase);

    const int pg = selectedPageIndex();
    const int pageStart = pg * Soundboard::padsPerPage;
    for (int i = 0; i < Soundboard::padsPerPage; ++i)
        if (board.getPadInfo (pageStart + i).file.isEmpty())
            return pageStart + i;
    for (int p = 0; p < Soundboard::numPads; ++p)
        if (board.getPadInfo (p).file.isEmpty())
            return p;
    return -1;
}

void SoundboardBrowser::applyLoadedFileToPad (int pad, const juce::File& file, const MyinstantsSound& sound)
{
    juce::String error;
    if (! board.loadPad (pad, file, error))
    {
        setStatus (error, true);
        return;
    }

    if (sound.title.isNotEmpty())
        board.renamePad (pad, sound.title);
    if (sound.hasColour)
        board.setPadColour (pad, nearestPadColourIndex (sound.colourArgb));

    refreshTargetPads();
    list.updateContent();

    const int pg = pad / Soundboard::padsPerPage;
    const int slot = pad % Soundboard::padsPerPage + 1;
    setStatus ("Loaded \"" + sound.title + "\" onto Pad " + juce::String (pad + 1)
               + " (" + kPageNames[pg] + juce::String (slot) + ").");

    if (onBoardChanged)
        onBoardChanged();
}

void SoundboardBrowser::cancelActiveJob()
{
    cancelFlag.store (true, std::memory_order_release);
    jobGeneration.fetch_add (1, std::memory_order_acq_rel);
    busy = false;
}

void SoundboardBrowser::startFetchJob (const juce::String& url,
                                       const juce::String& description,
                                       int targetPage,
                                       int rollbackPage,
                                       bool fromSearchInput)
{
    cancelActiveJob();
    cancelFlag.store (false, std::memory_order_release);
    const auto gen = jobGeneration.fetch_add (1, std::memory_order_acq_rel) + 1;

    busy = true;
    setStatus ("Loading " + description + (targetPage > 1 ? (" (Page " + juce::String (targetPage) + ")") : "") + "...");
    updatePaginationControls();

    WorkerThread::Job job;
    job.generation = gen;
    job.kind = JobKind::FetchUrl;
    job.url = url;
    job.description = description;
    job.targetPage = targetPage;
    job.rollbackPage = rollbackPage;
    job.fromSearchInput = fromSearchInput;
    worker->submit (std::move (job));
}

void SoundboardBrowser::startDownloadJob (JobKind kind, const MyinstantsSound& sound, int row, int targetPad)
{
    cancelActiveJob();
    cancelFlag.store (false, std::memory_order_release);
    const auto gen = jobGeneration.fetch_add (1, std::memory_order_acq_rel) + 1;

    busy = true;
    setStatus ("Downloading " + sound.title + "...");

    WorkerThread::Job job;
    job.generation = gen;
    job.kind = kind;
    job.items.push_back (sound);
    job.row = row;
    job.targetPad = targetPad;
    worker->submit (std::move (job));
}

void SoundboardBrowser::startBatchFillJob (std::vector<MyinstantsSound> items, std::vector<int> targetPads)
{
    cancelActiveJob();
    cancelFlag.store (false, std::memory_order_release);
    const auto gen = jobGeneration.fetch_add (1, std::memory_order_acq_rel) + 1;

    busy = true;
    setStatus ("Downloading " + juce::String ((int) targetPads.size()) + " sounds...");

    WorkerThread::Job job;
    job.generation = gen;
    job.kind = JobKind::DownloadFillPage;
    job.items = std::move (items);
    job.targetPads = std::move (targetPads);
    worker->submit (std::move (job));
}

void SoundboardBrowser::triggerFeedOrSearch (int newPage)
{
    const int rollbackPage = juce::jmax (1, currentPage);
    const int requestedPage = juce::jmax (1, newPage);
    previewingRow = -1;
    board.stopPreview();

    const auto query = searchEdit.getText().trim();
    if (usingSearchOrUrl && query.isNotEmpty())
    {
        bool directAudio = false;
        const auto url = MyinstantsClient::resolveInputUrl (query, requestedPage, directAudio);
        if (url.isEmpty())
        {
            setStatus ("Enter a search query or an http(s):// Myinstants or MP3 URL.", true);
            return;
        }
        isDirectAudioResult = directAudio;
        if (directAudio)
        {
            cancelActiveJob();
            currentPage = 1;
            hasNextPage = false;
            sounds.clear();
            sounds.push_back (MyinstantsClient::makeDirectSound (url));
            list.updateContent();
            setStatus ("Direct audio link ready to preview or load.");
            updatePaginationControls();
            return;
        }
        startFetchJob (url, query, requestedPage, rollbackPage, true);
        return;
    }

    isDirectAudioResult = false;
    if (feedBox.getSelectedId() == kLocalCacheFeedId)
    {
        loadLocalCacheFeed();
        return;
    }

    const int feedIndex = juce::jlimit (0, (int) MyinstantsClient::getFeeds().size() - 1,
                                        feedBox.getSelectedId() - kFeedIdBase);
    const auto& feed = MyinstantsClient::getFeeds()[(size_t) feedIndex];
    startFetchJob (MyinstantsClient::buildFeedUrl (feed.feed, requestedPage), feed.label, requestedPage, rollbackPage, false);
}

void SoundboardBrowser::loadLocalCacheFeed()
{
    cancelActiveJob();
    currentPage = 1;
    hasNextPage = false;
    sounds = MyinstantsClient::listCachedSounds (cacheDir);
    list.updateContent();
    setStatus (sounds.empty()
        ? "No downloaded sounds yet. Browse a feed to download sounds."
        : juce::String ((int) sounds.size()) + " cached sounds on disk.");
    updatePaginationControls();
}

void SoundboardBrowser::startPreview (int row)
{
    if (! juce::isPositiveAndBelow (row, (int) sounds.size()))
        return;

    if (previewingRow == row && board.isPreviewPlaying())
    {
        board.stopPreview();
        previewingRow = -1;
        stopPreviewButton.setEnabled (false);
        list.updateContent();
        return;
    }

    const auto& sound = sounds[(size_t) row];
    const auto cached = MyinstantsClient::cacheFileFor (sound, cacheDir);
    if (juce::File::isAbsolutePath (sound.audioUrl) && juce::File (sound.audioUrl).existsAsFile())
    {
        juce::String err;
        if (board.previewFile (juce::File (sound.audioUrl), err))
        {
            previewingRow = row;
            setStatus ("Previewing: " + sound.title);
        }
        else
        {
            setStatus (err, true);
        }
        stopPreviewButton.setEnabled (board.isPreviewPlaying());
        list.updateContent();
        return;
    }

    if (cached.existsAsFile() && cached.getSize() > 128)
    {
        juce::String err;
        if (board.previewFile (cached, err))
        {
            previewingRow = row;
            setStatus ("Previewing: " + sound.title);
        }
        else
        {
            setStatus (err, true);
        }
        stopPreviewButton.setEnabled (board.isPreviewPlaying());
        list.updateContent();
        return;
    }

    startDownloadJob (JobKind::DownloadPreview, sound, row, -1);
}

void SoundboardBrowser::loadSoundToPad (int row, int explicitPad)
{
    if (! juce::isPositiveAndBelow (row, (int) sounds.size()))
        return;

    const int pad = resolveTargetPadForLoad (explicitPad);
    if (pad < 0)
    {
        setStatus ("All 32 soundboard pads are full. Clear a pad or pick a specific pad slot.", true);
        return;
    }

    const auto& sound = sounds[(size_t) row];
    if (juce::File::isAbsolutePath (sound.audioUrl) && juce::File (sound.audioUrl).existsAsFile())
    {
        applyLoadedFileToPad (pad, juce::File (sound.audioUrl), sound);
        return;
    }

    const auto cached = MyinstantsClient::cacheFileFor (sound, cacheDir);
    if (cached.existsAsFile() && cached.getSize() > 128)
    {
        applyLoadedFileToPad (pad, cached, sound);
        return;
    }

    startDownloadJob (JobKind::DownloadForPad, sound, row, pad);
}

void SoundboardBrowser::fillEmptyPadsOnSelectedPage()
{
    if (sounds.empty())
    {
        setStatus ("No sounds in the list to fill pads with.", true);
        return;
    }

    const int pg = selectedPageIndex();
    const int pageStart = pg * Soundboard::padsPerPage;
    std::vector<int> emptyPads;
    for (int i = 0; i < Soundboard::padsPerPage; ++i)
        if (board.getPadInfo (pageStart + i).file.isEmpty())
            emptyPads.push_back (pageStart + i);

    if (emptyPads.empty())
    {
        setStatus ("All 8 pads on Page " + juce::String (kPageNames[pg]) + " are already loaded.", true);
        return;
    }

    std::vector<MyinstantsSound> toLoad;
    std::vector<int> targets;
    for (const auto& s : sounds)
    {
        if (targets.size() >= emptyPads.size())
            break;
        const auto cached = MyinstantsClient::cacheFileFor (s, cacheDir);
        if (padSlotLoadedWith (board, cached, s.audioUrl) >= 0)
            continue;
        targets.push_back (emptyPads[targets.size()]);
        toLoad.push_back (s);
    }

    if (toLoad.empty())
    {
        setStatus ("Every sound in this list is already loaded on your soundboard.", true);
        return;
    }

    startBatchFillJob (std::move (toLoad), std::move (targets));
}

void SoundboardBrowser::deleteFromCache (int row)
{
    if (! juce::isPositiveAndBelow (row, (int) sounds.size()))
        return;

    const auto& s = sounds[(size_t) row];
    const auto f = juce::File::isAbsolutePath (s.audioUrl)
                 ? juce::File (s.audioUrl)
                 : MyinstantsClient::cacheFileFor (s, cacheDir);
    if (! f.existsAsFile())
        return;

    if (previewingRow == row)
    {
        board.stopPreview();
        previewingRow = -1;
    }
    f.deleteFile();
    setStatus ("Removed " + s.title + " from local cache.");
    if (! usingSearchOrUrl && feedBox.getSelectedId() == kLocalCacheFeedId)
        loadLocalCacheFeed();
    else
        list.repaint();
}

void SoundboardBrowser::showRowMenu (int row, juce::Component* anchor)
{
    if (! juce::isPositiveAndBelow (row, (int) sounds.size()))
        return;

    const auto& s = sounds[(size_t) row];
    const auto cached = MyinstantsClient::cacheFileFor (s, cacheDir);
    const bool isCached = juce::File::isAbsolutePath (s.audioUrl) || cached.existsAsFile();

    juce::PopupMenu menu, padSubmenu;
    for (int p = 0; p < Soundboard::numPads; ++p)
    {
        const int pg = p / Soundboard::padsPerPage;
        const int slot = p % Soundboard::padsPerPage + 1;
        const auto info = board.getPadInfo (p);
        juce::String label = "Pad " + juce::String (p + 1) + " (" + kPageNames[pg] + juce::String (slot) + ")";
        if (info.name.isNotEmpty())
            label << " - " << info.name;
        padSubmenu.addItem (label, [this, row, p] { loadSoundToPad (row, p); });
    }

    menu.addItem ("Preview", [this, row] { startPreview (row); });
    menu.addSubMenu ("Load onto pad", padSubmenu);
    if (s.pageUrl.startsWithIgnoreCase ("https://"))
    {
        menu.addSeparator();
        menu.addItem ("Open on Myinstants", [url = s.pageUrl] { juce::URL (url).launchInDefaultBrowser(); });
    }
    if (isCached)
    {
        menu.addSeparator();
        menu.addItem ("Delete from cache", [this, row] { deleteFromCache (row); });
    }

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (anchor));
}

void SoundboardBrowser::setStatus (const juce::String& text, bool isError)
{
    statusText = text;
    statusIsError = isError;
    repaint (statusArea);
}

void SoundboardBrowser::updatePaginationControls()
{
    const bool onlinePaged = ! isDirectAudioResult && (usingSearchOrUrl || feedBox.getSelectedId() != kLocalCacheFeedId);
    prevPageButton.setEnabled (onlinePaged && currentPage > 1 && ! busy);
    nextPageButton.setEnabled (onlinePaged && hasNextPage && ! sounds.empty() && ! busy);
    pageLabel.setText (onlinePaged ? ("Page " + juce::String (currentPage)) : "Local", juce::dontSendNotification);
    fillPageButton.setEnabled (! sounds.empty() && ! busy);
}

void SoundboardBrowser::timerCallback()
{
    const bool playing = board.isPreviewPlaying();
    if (stopPreviewButton.isEnabled() != playing)
        stopPreviewButton.setEnabled (playing);

    if (previewingRow >= 0 && ! playing)
    {
        previewingRow = -1;
        list.updateContent();
    }
}

void SoundboardBrowser::paintListBoxItem (int, juce::Graphics&, int, int, bool)
{
    // Drawn by RowComponent.
}

juce::Component* SoundboardBrowser::refreshComponentForRow (int row, bool selected, juce::Component* existing)
{
    if (! juce::isPositiveAndBelow (row, (int) sounds.size()))
    {
        delete existing;
        return nullptr;
    }

    auto* comp = dynamic_cast<RowComponent*> (existing);
    if (comp == nullptr)
        comp = new RowComponent (*this);
    comp->update (row, selected);
    return comp;
}

void SoundboardBrowser::listBoxItemDoubleClicked (int row, const juce::MouseEvent&)
{
    startPreview (row);
}

void SoundboardBrowser::lookAndFeelChanged()
{
    searchEdit.setColour (juce::TextEditor::backgroundColourId, Theme::p().selBg);
    searchEdit.setColour (juce::TextEditor::textColourId, Theme::p().text);
    searchEdit.setColour (juce::TextEditor::outlineColourId, Theme::p().controlEdge);
    searchEdit.applyColourToAllText (Theme::p().text, true);
    repaint();
}

void SoundboardBrowser::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.window);

    Theme::drawLegend (g, "Page", pageLegend);
    Theme::drawLegend (g, "Target", targetLegend);

    g.setColour (t.well);
    g.fillRoundedRectangle (listFrame.toFloat(), Theme::controlRadius);
    g.setColour (t.line);
    g.drawRoundedRectangle (listFrame.toFloat().reduced (0.5f), Theme::controlRadius, 1.0f);

    g.setFont (Theme::ui (12.0f));
    g.setColour (statusIsError ? t.mute : t.textDim);
    g.drawFittedText (statusText, statusArea, juce::Justification::centredLeft, 1, 0.85f);
}

void SoundboardBrowser::resized()
{
    auto r = getLocalBounds().reduced (Theme::s3);

    // Row 1: Feed/Category selector + Search/URL bar
    auto top = r.removeFromTop (28);
    feedBox.setBounds (top.removeFromLeft (168));
    top.removeFromLeft (Theme::s2);
    searchButton.setBounds (top.removeFromRight (78));
    top.removeFromRight (Theme::s2);
    searchEdit.setBounds (top);

    r.removeFromTop (Theme::s2);

    // Row 2: Page selector, target pad selector, Fill empty button
    auto targetRow = r.removeFromTop (28);
    pageLegend = targetRow.removeFromLeft (38);
    pageBox.setBounds (targetRow.removeFromLeft (92));
    targetRow.removeFromLeft (Theme::s3);
    targetLegend = targetRow.removeFromLeft (50);
    fillPageButton.setBounds (targetRow.removeFromRight (96));
    targetRow.removeFromRight (Theme::s2);
    targetPadBox.setBounds (targetRow);

    r.removeFromTop (Theme::s2);

    // Bottom bar: status + pagination + stop preview + cache folder
    auto bottom = r.removeFromBottom (28);
    cacheFolderButton.setBounds (bottom.removeFromRight (92));
    bottom.removeFromRight (Theme::s2);
    stopPreviewButton.setBounds (bottom.removeFromRight (92));
    bottom.removeFromRight (Theme::s3);
    nextPageButton.setBounds (bottom.removeFromRight (64));
    pageLabel.setBounds (bottom.removeFromRight (58));
    prevPageButton.setBounds (bottom.removeFromRight (64));
    bottom.removeFromRight (Theme::s2);
    statusArea = bottom;

    r.removeFromBottom (Theme::s2);

    listFrame = r;
    list.setBounds (r.reduced (2));
}
