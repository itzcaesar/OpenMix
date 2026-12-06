#include "ui/SoundboardBrowser.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <cmath>

namespace
{
    constexpr int kFeedIdBase = 1;
    constexpr int kLocalCacheFeedId = 100;

    // Matches the 8 pad accent colours in SoundboardPanel.cpp.
    constexpr juce::uint32 kPadAccents[] {
        0xfff0a23b, 0xffe5484d, 0xff3ec46d, 0xff5b9ef0,
        0xffefb3c6, 0xfff3d36b, 0xffa7d7a0, 0xff8f8f9a
    };

    const char* const kPageNames[] { "A", "B", "C", "D" };

    struct QuickFeedSpec
    {
        const char* label;
        bool isLocal;
        int feedIndex;
    };

    // Indices correspond to MyinstantsClient::getFeeds().
    constexpr QuickFeedSpec kQuickFeeds[] {
        { "Trending",  false, 0 },
        { "Best",      false, 1 },
        { "Memes",     false, 3 },
        { "Games",     false, 4 },
        { "SFX",       false, 5 },
        { "Anime",     false, 6 },
        { "Local",     true,  -1 }
    };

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

    juce::String formatShortPadName (int pad)
    {
        const int pg = pad / Soundboard::padsPerPage;
        const int slot = pad % Soundboard::padsPerPage + 1;
        return juce::String (kPageNames[pg]) + juce::String (slot);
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
                    safe->batchProgress = -1.0f;
                    safe->activeDownloadRow = -1;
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
                            safe->setStatus ("No sounds found for \"" + desc + "\".");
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
                        ? ("No sounds found for \"" + desc + "\".")
                        : juce::String ((int) safe->sounds.size()) + juce::String::fromUTF8 (" sounds \xc2\xb7 ") + desc
                          + juce::String::fromUTF8 (" \xc2\xb7 Page ") + juce::String (safe->currentPage),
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
                    safe->batchProgress = -1.0f;
                    safe->activeDownloadRow = -1;
                    safe->updatePaginationControls();

                    if (! ok)
                    {
                        safe->setStatus (error, true);
                        safe->list.updateContent();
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
                        safe->list.updateContent();
                    }
                    else
                    {
                        safe->applyLoadedFileToPad (pad, file, sound.title, sound.hasColour, sound.colourArgb);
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
                        safe->batchProgress = (float) i / (float) std::max (1, count);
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
                        safe->applyLoadedFileToPad (pad, file, sound.title, sound.hasColour, sound.colourArgb);
                    });
                }

                if (isStale (job.generation))
                    continue;

                juce::MessageManager::callAsync ([safe, gen = job.generation, loadedCount, count, lastError]
                {
                    if (safe == nullptr || gen != safe->jobGeneration.load (std::memory_order_acquire))
                        return;
                    safe->busy = false;
                    safe->batchProgress = -1.0f;
                    safe->activeDownloadRow = -1;
                    safe->updatePaginationControls();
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
// Interactive target tile in the 8-pad dock (click to target, double-click to trigger, right-click menu).
class SoundboardBrowser::PadTargetSlot : public juce::Component,
                                         public juce::SettableTooltipClient
{
public:
    PadTargetSlot (SoundboardBrowser& o, int s) : owner (o), slotIndex (s)
    {
        makeClickable (*this);
    }

    void refresh()
    {
        const int globalPad = owner.selectedPageIndex() * Soundboard::padsPerPage + slotIndex;
        const auto info = owner.board.getPadInfo (globalPad);
        const bool isEmpty = info.file.isEmpty();

        const auto slotName = formatShortPadName (globalPad);
        juce::String tip = "Pad " + juce::String (globalPad + 1) + " (" + slotName + "): ";
        tip << (isEmpty ? "Empty — click to target this slot" : (info.name + " — click to target/replace, double-click to play"));
        setTooltip (tip);
        repaint();
    }

    void mouseEnter (const juce::MouseEvent&) override { hovered = true; repaint(); }
    void mouseExit  (const juce::MouseEvent&) override { hovered = false; repaint(); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const int globalPad = owner.selectedPageIndex() * Soundboard::padsPerPage + slotIndex;
        if (e.mods.isPopupMenu())
        {
            owner.showPadSlotMenu (globalPad, this);
            return;
        }
        owner.selectExplicitTargetPad (globalPad);
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        const int globalPad = owner.selectedPageIndex() * Soundboard::padsPerPage + slotIndex;
        if (owner.board.getPadInfo (globalPad).file.isNotEmpty())
            owner.board.trigger (globalPad);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::p();
        const int globalPad = owner.selectedPageIndex() * Soundboard::padsPerPage + slotIndex;
        const auto info = owner.board.getPadInfo (globalPad);
        const bool isEmpty = info.file.isEmpty();
        const int resolvedTarget = owner.resolveTargetPadForLoad (-1);
        const bool isTarget = (resolvedTarget == globalPad);
        const bool isExplicit = (owner.explicitTargetPad == globalPad);
        const bool playing = owner.board.isPlaying (globalPad);

        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        auto fill = isEmpty ? t.well : (t.dark ? t.raised.withAlpha (0.86f) : t.panel);
        if (hovered)
            fill = fill.brighter (0.06f);
        g.setColour (fill);
        g.fillRoundedRectangle (r, 4.0f);

        if (isTarget)
        {
            g.setColour (t.accent.withAlpha (isExplicit ? 0.16f : 0.08f));
            g.fillRoundedRectangle (r, 4.0f);
        }

        const auto borderCol = playing   ? t.meterLow
                             : isTarget  ? t.accent
                             : hovered   ? t.controlEdge
                             : isEmpty   ? t.line.withAlpha (0.6f)
                                         : t.line;
        g.setColour (borderCol);
        g.drawRoundedRectangle (r, 4.0f, isTarget || playing ? 1.5f : 1.0f);

        // Bottom accent strip for loaded pads
        if (! isEmpty)
        {
            const int colIdx = (info.colour >= 0 && info.colour < (int) std::size (kPadAccents))
                             ? info.colour
                             : (slotIndex % (int) std::size (kPadAccents));
            g.setColour (juce::Colour (kPadAccents[colIdx]));
            g.fillRoundedRectangle (r.getX() + 3.0f, r.getBottom() - 3.5f, r.getWidth() - 6.0f, 2.2f, 1.0f);
        }

        auto inner = getLocalBounds().reduced (6, 4);
        auto top = inner.removeFromTop (14);

        g.setFont (Theme::mono (10.0f));
        g.setColour (isTarget ? t.accent : t.textFaint);
        g.drawText (formatShortPadName (globalPad), top.removeFromLeft (24), juce::Justification::centredLeft, false);

        if (isTarget)
        {
            g.setFont (Theme::mono (9.0f));
            g.setColour (t.accent);
            g.drawText (isExplicit ? "LOCK" : "NEXT", top, juce::Justification::centredRight, false);
        }
        else if (playing)
        {
            g.setColour (t.meterLow);
            g.fillEllipse (top.removeFromRight (8).withSizeKeepingCentre (6, 6).toFloat());
        }

        g.setFont (Theme::ui (11.0f, ! isEmpty));
        g.setColour (isEmpty ? t.textFaint : t.text);
        g.drawText (isEmpty ? juce::String ("Empty") : info.name, inner.withTrimmedBottom (2),
                    juce::Justification::centredLeft, true);
    }

private:
    SoundboardBrowser& owner;
    int slotIndex = 0;
    bool hovered = false;
};

//==============================================================================
class SoundboardBrowser::RowComponent : public juce::Component
{
public:
    explicit RowComponent (SoundboardBrowser& owner_) : owner (owner_)
    {
        makeButtonVariant (previewBtn, "subtle");
        makeButtonVariant (loadBtn, "primary");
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
        const bool isDownloading = (owner.busy && owner.activeDownloadRow == row);

        previewBtn.setButtonText (isDownloading ? "Loading..." : isPreviewing ? "Stop" : "Preview");
        previewBtn.setEnabled (! isDownloading);
        if (isPreviewing)
        {
            makeLamp (previewBtn, "key");
            previewBtn.setToggleState (true, juce::dontSendNotification);
        }
        else
        {
            previewBtn.getProperties().remove ("lamp");
            makeButtonVariant (previewBtn, "subtle");
            previewBtn.setToggleState (false, juce::dontSendNotification);
        }

        const int targetPad = owner.resolveTargetPadForLoad (-1);
        if (targetPad >= 0)
        {
            const bool padOccupied = owner.board.getPadInfo (targetPad).file.isNotEmpty();
            const auto tag = formatShortPadName (targetPad);
            loadBtn.setButtonText (padOccupied ? ("Replace " + tag) : ("+ Pad " + tag));
            makeButtonVariant (loadBtn, padOccupied ? "subtle" : "primary");
            loadBtn.setEnabled (! isDownloading);
        }
        else
        {
            loadBtn.setButtonText ("All Full");
            makeButtonVariant (loadBtn, "subtle");
            loadBtn.setEnabled (false);
        }

        repaint();
    }

    void mouseEnter (const juce::MouseEvent&) override { hovered = true; repaint(); }
    void mouseExit  (const juce::MouseEvent&) override { hovered = false; repaint(); }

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
        const bool isPreviewing = (owner.previewingRow == row && owner.board.isPreviewPlaying());

        if (isPreviewing)
        {
            g.setColour (t.accent.withAlpha (0.11f));
            g.fillRect (r);
            g.setColour (t.accent);
            g.fillRect (r.getX(), r.getY() + 4, 3, r.getHeight() - 8);
        }
        else if (selected)
        {
            g.setColour (t.selBg);
            g.fillRect (r);
            g.setColour (t.accent.withAlpha (0.7f));
            g.fillRect (r.getX(), r.getY() + 6, 2, r.getHeight() - 12);
        }
        else if (hovered)
        {
            g.setColour (t.dark ? t.raised.withAlpha (0.38f) : t.panel.withAlpha (0.55f));
            g.fillRect (r);
        }
        else if (row % 2 == 1)
        {
            g.setColour (t.panel.withAlpha (0.28f));
            g.fillRect (r);
        }

        g.setColour (t.line.withAlpha (0.45f));
        g.fillRect (r.removeFromBottom (1));

        const bool narrow = getWidth() < 420;
        auto inner = r.reduced (narrow ? 6 : 10, 6);
        inner.removeFromRight (narrow ? 112 : 184);   // Preview + Load button column

        // Crisp vertical colour bar on the left (matching console tape strips; no circle icon)
        if (s.hasColour)
        {
            auto bar = inner.removeFromLeft (4).reduced (0, 2).toFloat();
            g.setColour (juce::Colour (s.colourArgb));
            g.fillRoundedRectangle (bar, 2.0f);
            inner.removeFromLeft (9);
        }

        if (isPreviewing)
        {
            // Clean 3-bar equalizer glyph while previewing
            auto eqArea = inner.removeFromLeft (14);
            const float cx = (float) eqArea.getCentreX(), cy = (float) eqArea.getCentreY();
            g.setColour (t.accent);
            g.fillRoundedRectangle (cx - 4.5f, cy - 3.0f, 2.2f, 6.0f, 1.0f);
            g.fillRoundedRectangle (cx - 1.1f, cy - 5.0f, 2.2f, 10.0f, 1.0f);
            g.fillRoundedRectangle (cx + 2.3f, cy - 3.0f, 2.2f, 6.0f, 1.0f);
            inner.removeFromLeft (6);
        }

        const auto cached = MyinstantsClient::cacheFileFor (s, owner.cacheDir);
        const bool isCached = juce::File::isAbsolutePath (s.audioUrl)
                           || (cached.existsAsFile() && cached.getSize() > 128);
        const int loadedPad = padSlotLoadedWith (owner.board, cached, s.audioUrl);

        auto top = inner.removeFromTop (21);
        g.setColour (t.text);
        g.setFont (Theme::ui (13.5f, true));
        g.drawFittedText (s.title, top, juce::Justification::centredLeft, 1, 0.85f);

        // Metadata badges row
        auto metaRow = inner;
        auto drawBadge = [&] (const juce::String& txt, juce::Colour fg, juce::Colour bg)
        {
            const auto badgeFont = Theme::mono (9.5f);
            g.setFont (badgeFont);
            const int bw = juce::jmax (38, juce::GlyphArrangement::getStringWidthInt (badgeFont, txt) + 12);
            if (metaRow.getWidth() < bw + 4)
                return;
            auto b = metaRow.removeFromLeft (bw).withSizeKeepingCentre (bw, 16).toFloat();
            g.setColour (bg);
            g.fillRoundedRectangle (b, 3.0f);
            g.setColour (fg);
            g.drawText (txt, b, juce::Justification::centred, false);
            metaRow.removeFromLeft (6);
        };

        if (loadedPad >= 0)
            drawBadge ("ON " + formatShortPadName (loadedPad), t.accent, t.accent.withAlpha (0.16f));
        if (isCached)
            drawBadge ("CACHED", t.meterLow, t.meterLow.withAlpha (0.14f));
        if (isPreviewing)
            drawBadge ("PLAYING", t.accent, t.accent.withAlpha (0.18f));

        const juce::String sub = s.slug.isNotEmpty() ? s.slug : s.audioUrl;
        if (sub.isNotEmpty() && metaRow.getWidth() > 24)
        {
            g.setColour (t.textFaint);
            g.setFont (Theme::mono (10.5f));
            g.drawText (sub, metaRow, juce::Justification::centredLeft, true);
        }
    }

    void resized() override
    {
        const bool narrow = getWidth() < 420;
        previewBtn.setButtonText (narrow ? "Play" : "Preview");
        loadBtn.setButtonText (narrow ? "+Pad" : "+ Pad");
        auto r = getLocalBounds().reduced (narrow ? 6 : 10, 11);
        loadBtn.setBounds (r.removeFromRight (narrow ? 54 : 94));
        r.removeFromRight (narrow ? 4 : 6);
        previewBtn.setBounds (r.removeFromRight (narrow ? 44 : 76));
    }

private:
    SoundboardBrowser& owner;
    int row = 0;
    bool selected = false;
    bool hovered = false;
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
      onBoardChanged (std::move (onChangedCb)),
      activePage (juce::jlimit (0, 3, initialPage)),
      explicitTargetPad (juce::isPositiveAndBelow (initialTargetPad, Soundboard::numPads) ? initialTargetPad : -1)
{
    setWantsKeyboardFocus (true);

    // Search bar & utility buttons
    searchEdit.setFont (Theme::ui (12.5f));
    searchEdit.setIndents (8, 5);
    searchEdit.setTextToShowWhenEmpty ("Search sounds / filter Local, or paste a URL...", Theme::p().textFaint);
    searchEdit.setTooltip ("Search Myinstants, Wikimedia Commons, or Openverse, filter Local Cache live, or paste an audio/soundboard URL.");
    searchEdit.onTextChange = [this]
    {
        clearSearchButton.setVisible (searchEdit.getText().isNotEmpty());
        resized();
        if (! usingSearchOrUrl && feedBox.getSelectedId() == kLocalCacheFeedId)
            applyLocalFilter();
    };
    searchEdit.onReturnKey = [this]
    {
        const auto q = searchEdit.getText().trim();
        if (! usingSearchOrUrl && feedBox.getSelectedId() == kLocalCacheFeedId && ! q.containsIgnoreCase ("://"))
        {
            applyLocalFilter();
            return;
        }
        usingSearchOrUrl = q.isNotEmpty();
        triggerFeedOrSearch (1);
    };
    addAndMakeVisible (searchEdit);

    makeButtonVariant (clearSearchButton, "subtle");
    clearSearchButton.setTooltip ("Clear search filter and reload the active feed.");
    clearSearchButton.onClick = [this]
    {
        searchEdit.clear();
        usingSearchOrUrl = false;
        triggerFeedOrSearch (1);
    };
    addChildComponent (clearSearchButton);

    makeButtonVariant (searchButton, "primary");
    searchButton.setTooltip ("Search Myinstants or open the pasted URL.");
    searchButton.onClick = [this]
    {
        const auto q = searchEdit.getText().trim();
        usingSearchOrUrl = q.isNotEmpty();
        triggerFeedOrSearch (1);
    };
    addAndMakeVisible (searchButton);

    makeClickable (localFileButton);
    localFileButton.setTooltip ("Load an audio file (WAV, MP3, FLAC, Ogg, M4A) from this PC onto the selected pad.");
    localFileButton.onClick = [this] { browseLocalAudioFile(); };
    addAndMakeVisible (localFileButton);

    makeButtonVariant (cacheFolderButton, "subtle");
    cacheFolderButton.setTooltip ("Open %APPDATA%\\OpenMix\\SoundboardCache in Explorer.");
    cacheFolderButton.onClick = [this]
    {
        cacheDir.createDirectory();
        cacheDir.startAsProcess();
    };
    addAndMakeVisible (cacheFolderButton);

    makeButtonVariant (popOutButton, "subtle");
    popOutButton.setTooltip ("Open the full Soundboard browser in a pop-out window.");
    popOutButton.onClick = [this] { if (onPopOutCallback) onPopOutCallback(); };
    addChildComponent (popOutButton);

    sourceBox.addItem ("Myinstants", 1);
    sourceBox.addItem ("Wikimedia SFX", 2);
    sourceBox.addItem ("Openverse CC", 3);
    sourceBox.setSelectedId (1, juce::dontSendNotification);
    sourceBox.setTooltip ("Choose which online sound library to browse and search.");
    sourceBox.onChange = [this]
    {
        const int id = sourceBox.getSelectedId();
        activeSource = id == 2 ? MyinstantsClient::Source::Wikimedia
                     : id == 3 ? MyinstantsClient::Source::Openverse
                               : MyinstantsClient::Source::Myinstants;
        if (feedBox.getSelectedId() == kLocalCacheFeedId)
            feedBox.setSelectedId (kFeedIdBase, juce::dontSendNotification);
        syncFeedUiSelection();
        triggerFeedOrSearch (1);
    };
    makeClickable (sourceBox);
    addAndMakeVisible (sourceBox);

    // Quick feed bar + full feed ComboBox
    for (int i = 0; i < kQuickFeedCount; ++i)
    {
        auto& btn = quickFeedBtns[(size_t) i];
        btn.setButtonText (kQuickFeeds[i].label);
        makeLamp (btn, "key");
        btn.onClick = [this, i]
        {
            if (kQuickFeeds[i].isLocal)
                selectLocalCacheFeed();
            else
                selectFeedByIndex (kQuickFeeds[i].feedIndex);
        };
        addAndMakeVisible (btn);
    }

    const auto& feeds = MyinstantsClient::getFeeds();
    for (int i = 0; i < (int) feeds.size(); ++i)
        feedBox.addItem (feeds[(size_t) i].label, kFeedIdBase + i);
    feedBox.addSeparator();
    feedBox.addItem ("Downloaded (Local Cache)", kLocalCacheFeedId);
    feedBox.setSelectedId (kFeedIdBase, juce::dontSendNotification);
    feedBox.setTooltip ("All Myinstants categories & feeds.");
    feedBox.onChange = [this]
    {
        searchEdit.clear();
        clearSearchButton.setVisible (false);
        usingSearchOrUrl = false;
        syncFeedUiSelection();
        triggerFeedOrSearch (1);
    };
    makeClickable (feedBox);
    addAndMakeVisible (feedBox);

    // Visual 8-pad target dock
    for (int p = 0; p < 4; ++p)
    {
        auto& pb = pageButtons[(size_t) p];
        pb.setButtonText (kPageNames[p]);
        pb.setConnectedEdges ((p > 0 ? juce::Button::ConnectedOnLeft : 0)
                            | (p < 3 ? juce::Button::ConnectedOnRight : 0));
        makeLamp (pb, "key");
        pb.setTooltip ("Select Soundboard Page " + juce::String (kPageNames[p]));
        pb.onClick = [this, p] { selectPage (p); };
        addAndMakeVisible (pb);
    }

    makeLamp (autoTargetBtn, "key");
    autoTargetBtn.setTooltip ("Automatically load onto the next empty pad on this page.");
    autoTargetBtn.onClick = [this] { selectExplicitTargetPad (-1); };
    addAndMakeVisible (autoTargetBtn);

    makeButtonVariant (fillPageButton, "primary");
    fillPageButton.setTooltip ("Download sounds from the results below into every empty pad on the selected page.");
    fillPageButton.onClick = [this] { fillEmptyPadsOnSelectedPage(); };
    addAndMakeVisible (fillPageButton);

    for (int s = 0; s < Soundboard::padsPerPage; ++s)
    {
        padSlots[(size_t) s] = std::make_unique<PadTargetSlot> (*this, s);
        addAndMakeVisible (*padSlots[(size_t) s]);
    }

    // ListBox (hide scrollbars visually while allowing mouse-wheel and keyboard scrolling)
    list.setRowHeight (54);
    list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list.setColour (juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
    if (auto* vp = list.getViewport())
    {
        vp->setScrollBarsShown (false, false, true, false);
        vp->setScrollBarThickness (0);
    }
    addAndMakeVisible (list);

    // Bottom bar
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

    makeButtonVariant (stopPreviewButton, "subtle");
    stopPreviewButton.setTooltip ("Stop the currently previewing sound.");
    stopPreviewButton.setEnabled (false);
    stopPreviewButton.onClick = [this]
    {
        board.stopPreview();
        previewingRow = -1;
        stopPreviewButton.setEnabled (false);
        list.updateContent();
    };
    addAndMakeVisible (stopPreviewButton);

    makeButtonVariant (cancelJobButton, "danger");
    cancelJobButton.setTooltip ("Abort the active fetch or batch download.");
    cancelJobButton.onClick = [this]
    {
        cancelActiveJob();
        setStatus ("Cancelled.");
        updatePaginationControls();
        list.updateContent();
    };
    addChildComponent (cancelJobButton);

    worker = std::make_unique<WorkerThread> (*this, cacheDir, jobGeneration, cancelFlag);

    syncFeedUiSelection();
    updateTargetUi();
    setSize (820, 620);
    startTimerHz (12);
}

void SoundboardBrowser::visibilityChanged()
{
    if (! initialFetchDone && isShowing())
    {
        initialFetchDone = true;
        triggerFeedOrSearch (1);
    }
}

void SoundboardBrowser::setEmbeddedMode (bool embedded, std::function<void()> onPopOut)
{
    embeddedMode = embedded;
    onPopOutCallback = std::move (onPopOut);
    popOutButton.setVisible (embedded && onPopOutCallback != nullptr);
    cacheFolderButton.setVisible (! embedded);
    autoTargetBtn.setVisible (! embedded);
    fillPageButton.setVisible (! embedded);
    for (auto& b : quickFeedBtns) b.setVisible (! embedded);
    for (auto& b : pageButtons) b.setVisible (! embedded);
    for (auto& s : padSlots) if (s != nullptr) s->setVisible (! embedded);
    searchButton.setButtonText (embedded ? "Go" : "Search");
    localFileButton.setButtonText (embedded ? "File..." : "Local file...");
    stopPreviewButton.setButtonText (embedded ? "Stop" : "Stop preview");
    resized();
    repaint();
}

SoundboardBrowser::~SoundboardBrowser()
{
    stopTimer();
    cancelActiveJob();
    worker.reset();
    board.stopPreview();
}

void SoundboardBrowser::selectFeedByIndex (int feedIndex)
{
    searchEdit.clear();
    clearSearchButton.setVisible (false);
    usingSearchOrUrl = false;
    feedBox.setSelectedId (kFeedIdBase + feedIndex, juce::dontSendNotification);
    syncFeedUiSelection();
    triggerFeedOrSearch (1);
}

void SoundboardBrowser::selectLocalCacheFeed()
{
    usingSearchOrUrl = false;
    feedBox.setSelectedId (kLocalCacheFeedId, juce::dontSendNotification);
    syncFeedUiSelection();
    triggerFeedOrSearch (1);
}

void SoundboardBrowser::syncFeedUiSelection()
{
    const int selId = feedBox.getSelectedId();
    for (int i = 0; i < kQuickFeedCount; ++i)
    {
        const bool match = ! usingSearchOrUrl
                        && (kQuickFeeds[i].isLocal ? (selId == kLocalCacheFeedId)
                                                   : (selId == kFeedIdBase + kQuickFeeds[i].feedIndex));
        quickFeedBtns[(size_t) i].setToggleState (match, juce::dontSendNotification);
    }
}

void SoundboardBrowser::selectPage (int pageIndex)
{
    activePage = juce::jlimit (0, 3, pageIndex);
    if (explicitTargetPad >= 0)
    {
        // Keep the same slot column (0..7) on the newly selected page when explicit mode is active.
        const int col = explicitTargetPad % Soundboard::padsPerPage;
        explicitTargetPad = activePage * Soundboard::padsPerPage + col;
    }
    updateTargetUi();
    list.updateContent();
}

void SoundboardBrowser::selectExplicitTargetPad (int padIndex)
{
    explicitTargetPad = juce::isPositiveAndBelow (padIndex, Soundboard::numPads) ? padIndex : -1;
    if (explicitTargetPad >= 0)
        activePage = explicitTargetPad / Soundboard::padsPerPage;
    updateTargetUi();
    list.updateContent();
}

void SoundboardBrowser::setTargetPad (int targetPad, int page)
{
    if (juce::isPositiveAndBelow (targetPad, Soundboard::numPads))
    {
        explicitTargetPad = targetPad;
        activePage = targetPad / Soundboard::padsPerPage;
    }
    else
    {
        explicitTargetPad = -1;
        activePage = juce::jlimit (0, 3, page);
    }
    updateTargetUi();
    list.updateContent();
}

void SoundboardBrowser::refreshTargetPads()
{
    updateTargetUi();
}

int SoundboardBrowser::countEmptyPadsOnSelectedPage() const
{
    int empty = 0;
    const int pageStart = activePage * Soundboard::padsPerPage;
    for (int i = 0; i < Soundboard::padsPerPage; ++i)
        if (board.getPadInfo (pageStart + i).file.isEmpty())
            ++empty;
    return empty;
}

void SoundboardBrowser::updateTargetUi()
{
    for (int p = 0; p < 4; ++p)
        pageButtons[(size_t) p].setToggleState (p == activePage, juce::dontSendNotification);

    autoTargetBtn.setToggleState (explicitTargetPad < 0, juce::dontSendNotification);

    for (int s = 0; s < Soundboard::padsPerPage; ++s)
        if (padSlots[(size_t) s] != nullptr)
            padSlots[(size_t) s]->refresh();

    const int emptyCount = countEmptyPadsOnSelectedPage();
    fillPageButton.setButtonText (emptyCount > 0
        ? ("Fill " + juce::String (emptyCount) + " empty")
        : ("Page " + juce::String (kPageNames[activePage]) + " full"));
    fillPageButton.setEnabled (emptyCount > 0 && ! sounds.empty() && ! busy);
    repaint (targetCardRect);
}

int SoundboardBrowser::resolveTargetPadForLoad (int explicitPad) const
{
    if (juce::isPositiveAndBelow (explicitPad, Soundboard::numPads))
        return explicitPad;
    if (juce::isPositiveAndBelow (explicitTargetPad, Soundboard::numPads))
        return explicitTargetPad;

    const int pageStart = activePage * Soundboard::padsPerPage;
    for (int i = 0; i < Soundboard::padsPerPage; ++i)
        if (board.getPadInfo (pageStart + i).file.isEmpty())
            return pageStart + i;
    for (int p = 0; p < Soundboard::numPads; ++p)
        if (board.getPadInfo (p).file.isEmpty())
            return p;
    return -1;
}

void SoundboardBrowser::applyLoadedFileToPad (int pad, const juce::File& file, const juce::String& title,
                                              bool hasColour, juce::uint32 colourArgb)
{
    juce::String error;
    if (! board.loadPad (pad, file, error))
    {
        setStatus (error, true);
        return;
    }

    if (title.isNotEmpty())
        board.renamePad (pad, title);
    if (hasColour)
        board.setPadColour (pad, nearestPadColourIndex (colourArgb));

    updateTargetUi();
    list.updateContent();

    const auto slotTag = formatShortPadName (pad);
    setStatus ("Loaded \"" + (title.isNotEmpty() ? title : file.getFileNameWithoutExtension())
               + "\" onto Pad " + juce::String (pad + 1) + " (" + slotTag + ").");

    if (onBoardChanged)
        onBoardChanged();
}

void SoundboardBrowser::browseLocalAudioFile()
{
    const int target = resolveTargetPadForLoad (-1);
    if (target < 0)
    {
        setStatus ("All 32 soundboard pads are full. Clear a pad or click a slot above to replace it.", true);
        return;
    }

    fileChooser = std::make_unique<juce::FileChooser> ("Load audio file onto Pad " + formatShortPadName (target),
                                                       cacheDir, "*.wav;*.mp3;*.flac;*.ogg;*.aiff;*.m4a;*.aac");
    juce::Component::SafePointer<SoundboardBrowser> safe (this);
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe, target] (const juce::FileChooser& fc)
    {
        if (safe == nullptr) return;
        const auto f = fc.getResult();
        if (f == juce::File()) return;
        safe->applyLoadedFileToPad (target, f, f.getFileNameWithoutExtension(), false, 0);
    });
}

void SoundboardBrowser::cancelActiveJob()
{
    cancelFlag.store (true, std::memory_order_release);
    jobGeneration.fetch_add (1, std::memory_order_acq_rel);
    busy = false;
    batchProgress = -1.0f;
    activeDownloadRow = -1;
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
    batchProgress = -1.0f;
    activeDownloadRow = -1;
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
    batchProgress = -1.0f;
    activeDownloadRow = row;
    setStatus ("Downloading \"" + sound.title + "\"...");
    updatePaginationControls();
    list.updateContent();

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
    batchProgress = 0.0f;
    activeDownloadRow = -1;
    setStatus ("Downloading " + juce::String ((int) targetPads.size()) + " sounds...");
    updatePaginationControls();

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
    syncFeedUiSelection();

    const auto query = searchEdit.getText().trim();
    if (usingSearchOrUrl && query.isNotEmpty())
    {
        bool directAudio = false;
        const auto url = MyinstantsClient::resolveInputUrl (activeSource, query, requestedPage, directAudio);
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
    startFetchJob (MyinstantsClient::buildFeedUrl (activeSource, feed.feed, requestedPage), feed.label, requestedPage, rollbackPage, false);
}

void SoundboardBrowser::loadLocalCacheFeed()
{
    cancelActiveJob();
    currentPage = 1;
    hasNextPage = false;
    allLocalCachedSounds = MyinstantsClient::listCachedSounds (cacheDir);
    applyLocalFilter();
}

void SoundboardBrowser::applyLocalFilter()
{
    const auto filter = searchEdit.getText().trim();
    sounds.clear();
    for (const auto& s : allLocalCachedSounds)
    {
        if (filter.isEmpty() || s.title.containsIgnoreCase (filter) || s.slug.containsIgnoreCase (filter))
            sounds.push_back (s);
    }
    list.updateContent();
    setStatus (allLocalCachedSounds.empty()
        ? "No downloaded sounds in local cache yet."
        : (filter.isEmpty()
            ? juce::String ((int) sounds.size()) + " cached sounds on disk."
            : juce::String ((int) sounds.size()) + " of " + juce::String ((int) allLocalCachedSounds.size()) + " cached sounds match \"" + filter + "\"."));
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
        setStatus ("All 32 soundboard pads are full. Click any pad tile above to replace it.", true);
        return;
    }

    const auto& sound = sounds[(size_t) row];
    if (juce::File::isAbsolutePath (sound.audioUrl) && juce::File (sound.audioUrl).existsAsFile())
    {
        applyLoadedFileToPad (pad, juce::File (sound.audioUrl), sound.title, sound.hasColour, sound.colourArgb);
        return;
    }

    const auto cached = MyinstantsClient::cacheFileFor (sound, cacheDir);
    if (cached.existsAsFile() && cached.getSize() > 128)
    {
        applyLoadedFileToPad (pad, cached, sound.title, sound.hasColour, sound.colourArgb);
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
        setStatus ("All " + juce::String (Soundboard::padsPerPage) + " pads on Page " + juce::String (kPageNames[pg]) + " are already loaded.", true);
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
    setStatus ("Removed \"" + s.title + "\" from local cache.");
    if (! usingSearchOrUrl && feedBox.getSelectedId() == kLocalCacheFeedId)
        loadLocalCacheFeed();
    else
        list.updateContent();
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
        const auto info = board.getPadInfo (p);
        juce::String label = formatShortPadName (p) + " (Pad " + juce::String (p + 1) + ")";
        label << " - " << (info.name.isNotEmpty() ? info.name : juce::String ("Empty"));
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

void SoundboardBrowser::showPadSlotMenu (int padIndex, juce::Component* anchor)
{
    if (! juce::isPositiveAndBelow (padIndex, Soundboard::numPads))
        return;

    const auto info = board.getPadInfo (padIndex);
    const bool hasFile = info.file.isNotEmpty();

    juce::PopupMenu menu;
    menu.addItem ("Target " + formatShortPadName (padIndex) + " for downloads", true, explicitTargetPad == padIndex,
                  [this, padIndex] { selectExplicitTargetPad (padIndex); });
    menu.addItem ("Play on Soundboard", hasFile, false, [this, padIndex] { board.trigger (padIndex); });
    menu.addSeparator();
    menu.addItem ("Clear pad", hasFile, false, [this, padIndex]
    {
        board.clearPad (padIndex);
        updateTargetUi();
        list.updateContent();
        if (onBoardChanged)
            onBoardChanged();
    });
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
    cancelJobButton.setVisible (busy);
    resized();
    updateTargetUi();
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

    if (busy)
    {
        busyPhase += 0.08f;
        if (busyPhase > 1.0f)
            busyPhase -= 1.0f;
        repaint (listFrame.withHeight (6));
    }

    // Keep live playing indicators on the 8 mini pad slots snappy.
    for (int s = 0; s < Soundboard::padsPerPage; ++s)
        if (board.isPlaying (activePage * Soundboard::padsPerPage + s))
            if (padSlots[(size_t) s] != nullptr)
                padSlots[(size_t) s]->repaint();
}

bool SoundboardBrowser::keyPressed (const juce::KeyPress& k)
{
    if (k.isKeyCode (juce::KeyPress::spaceKey) && ! searchEdit.hasKeyboardFocus (true))
    {
        const int sel = list.getSelectedRow();
        if (juce::isPositiveAndBelow (sel, (int) sounds.size()))
        {
            startPreview (sel);
            return true;
        }
    }
    if (k.isKeyCode (juce::KeyPress::returnKey) && ! searchEdit.hasKeyboardFocus (true))
    {
        const int sel = list.getSelectedRow();
        if (juce::isPositiveAndBelow (sel, (int) sounds.size()))
        {
            loadSoundToPad (sel);
            return true;
        }
    }
    return false;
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
    if (! embeddedMode)
        g.fillAll (t.window);

    // Target pad dock faceplate
    if (! embeddedMode && ! targetCardRect.isEmpty())
    {
        Theme::drawFaceplate (g, targetCardRect.toFloat());
        Theme::drawLegend (g, "TARGET PAD & PAGE", targetCardLegend);
    }

    // Main results container
    g.setColour (t.selBg);
    g.fillRoundedRectangle (listFrame.toFloat(), Theme::controlRadius);
    g.setColour (t.line);
    g.drawRoundedRectangle (listFrame.toFloat().reduced (0.5f), Theme::controlRadius, 1.0f);

    // Subtle animated activity bar across top of results frame when fetching / batch-downloading
    if (busy)
    {
        auto bar = listFrame.reduced (2, 1).removeFromTop (3).toFloat();
        g.setColour (t.accent.withAlpha (0.22f));
        g.fillRoundedRectangle (bar, 1.5f);
        g.setColour (t.accent);
        if (batchProgress >= 0.0f)
        {
            g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.04f, 1.0f, batchProgress)), 1.5f);
        }
        else
        {
            const float segW = bar.getWidth() * 0.24f;
            const float travel = bar.getWidth() - segW;
            const float xOff = 0.5f * (1.0f - std::cos (busyPhase * juce::MathConstants<float>::twoPi)) * travel;
            g.fillRoundedRectangle (bar.getX() + xOff, bar.getY(), segW, bar.getHeight(), 1.5f);
        }
    }

    if (sounds.empty())
    {
        g.setFont (Theme::ui (13.0f, false));
        g.setColour (t.textDim);
        const juce::String emptyTitle = busy ? "Fetching sounds..."
                                      : statusIsError ? statusText
                                                      : "No sounds to display yet";
        g.drawFittedText (emptyTitle, listFrame.reduced (28), juce::Justification::centred, 3);
    }

    g.setFont (Theme::ui (12.0f));
    g.setColour (statusIsError ? t.mute : t.textDim);
    g.drawFittedText (statusText, statusArea, juce::Justification::centredLeft, 1, 0.85f);
}

void SoundboardBrowser::resized()
{
    if (embeddedMode)
    {
        auto r = getLocalBounds();
        targetCardRect = {};
        targetCardLegend = {};

        auto row1 = r.removeFromTop (26);
        if (popOutButton.isVisible())
        {
            popOutButton.setBounds (row1.removeFromRight (60));
            row1.removeFromRight (4);
        }
        searchButton.setBounds (row1.removeFromRight (38));
        row1.removeFromRight (4);
        clearSearchButton.setBounds ({});
        searchEdit.setBounds (row1);

        r.removeFromTop (4);
        auto row2 = r.removeFromTop (24);
        localFileButton.setBounds (row2.removeFromRight (52));
        row2.removeFromRight (4);
        const int srcW = juce::jmax (90, row2.getWidth() / 2 - 2);
        sourceBox.setBounds (row2.removeFromLeft (srcW));
        row2.removeFromLeft (4);
        feedBox.setBounds (row2);

        r.removeFromTop (6);
        auto statusRow = r.removeFromBottom (18);
        if (cancelJobButton.isVisible())
        {
            cancelJobButton.setBounds (statusRow.removeFromRight (52));
            statusRow.removeFromRight (4);
        }
        statusArea = statusRow;
        r.removeFromBottom (4);

        auto navRow = r.removeFromBottom (22);
        const int btnW = navRow.getWidth() < 260 ? 42 : 48;
        stopPreviewButton.setBounds (navRow.removeFromRight (btnW));
        navRow.removeFromRight (4);
        nextPageButton.setBounds (navRow.removeFromRight (btnW));
        navRow.removeFromRight (4);
        prevPageButton.setBounds (navRow.removeFromLeft (btnW));
        navRow.removeFromLeft (4);
        pageLabel.setBorderSize ({ 0, 0, 0, 0 });
        pageLabel.setMinimumHorizontalScale (0.7f);
        pageLabel.setBounds (navRow);

        r.removeFromBottom (4);
        listFrame = r;
        list.setBounds (r.reduced (2).withTrimmedTop (busy ? 4 : 2));
        return;
    }

    auto r = getLocalBounds().reduced (Theme::s3);

    // Row 1: Search bar (+ clear when non-empty) + Search + Local file + Cache folder
    auto searchRow = r.removeFromTop (28);
    cacheFolderButton.setBounds (searchRow.removeFromRight (92));
    searchRow.removeFromRight (6);
    localFileButton.setBounds (searchRow.removeFromRight (88));
    searchRow.removeFromRight (6);
    searchButton.setBounds (searchRow.removeFromRight (74));
    searchRow.removeFromRight (6);
    if (clearSearchButton.isVisible())
    {
        clearSearchButton.setBounds (searchRow.removeFromRight (54));
        searchRow.removeFromRight (4);
    }
    searchEdit.setBounds (searchRow);

    r.removeFromTop (Theme::s2);

    // Row 2: Source selector + Quick category pills + full category dropdown
    auto feedRow = r.removeFromTop (26);
    sourceBox.setBounds (feedRow.removeFromLeft (128));
    feedRow.removeFromLeft (Theme::s2);
    feedBox.setBounds (feedRow.removeFromRight (160));
    feedRow.removeFromRight (Theme::s2);
    const int pillGap = 4;
    const int pillW = juce::jmax (54, (feedRow.getWidth() - (kQuickFeedCount - 1) * pillGap) / kQuickFeedCount);
    for (int i = 0; i < kQuickFeedCount; ++i)
    {
        const int w = (i == kQuickFeedCount - 1) ? feedRow.getWidth() : juce::jmin (pillW, feedRow.getWidth());
        quickFeedBtns[(size_t) i].setBounds (feedRow.removeFromLeft (w));
        if (i + 1 < kQuickFeedCount)
            feedRow.removeFromLeft (pillGap);
    }

    r.removeFromTop (Theme::s2);

    // Row 3: Visual 8-slot Target Pad Dock card
    targetCardRect = r.removeFromTop (96);
    auto cardInner = targetCardRect.reduced (10, 8);
    auto dockHdr = cardInner.removeFromTop (24);
    targetCardLegend = dockHdr.removeFromLeft (130);
    fillPageButton.setBounds (dockHdr.removeFromRight (104));
    dockHdr.removeFromRight (8);
    autoTargetBtn.setBounds (dockHdr.removeFromRight (118));
    dockHdr.removeFromRight (8);

    const int pgW = 30;
    for (int p = 0; p < 4; ++p)
        pageButtons[(size_t) p].setBounds (dockHdr.removeFromLeft (pgW));

    cardInner.removeFromTop (8);
    const int slotGap = 6;
    const int slotW = (cardInner.getWidth() - (Soundboard::padsPerPage - 1) * slotGap) / Soundboard::padsPerPage;
    for (int s = 0; s < Soundboard::padsPerPage; ++s)
    {
        const int w = (s == Soundboard::padsPerPage - 1) ? cardInner.getWidth() : slotW;
        if (padSlots[(size_t) s] != nullptr)
            padSlots[(size_t) s]->setBounds (cardInner.removeFromLeft (w));
        if (s + 1 < Soundboard::padsPerPage)
            cardInner.removeFromLeft (slotGap);
    }

    r.removeFromTop (Theme::s2);

    // Bottom bar: status + optional Cancel + pagination + Stop preview
    auto bottom = r.removeFromBottom (28);
    stopPreviewButton.setBounds (bottom.removeFromRight (94));
    bottom.removeFromRight (Theme::s2);
    nextPageButton.setBounds (bottom.removeFromRight (64));
    pageLabel.setBounds (bottom.removeFromRight (58));
    prevPageButton.setBounds (bottom.removeFromRight (64));
    bottom.removeFromRight (Theme::s2);
    if (cancelJobButton.isVisible())
    {
        cancelJobButton.setBounds (bottom.removeFromRight (66));
        bottom.removeFromRight (Theme::s2);
    }
    statusArea = bottom;

    r.removeFromBottom (Theme::s2);

    listFrame = r;
    list.setBounds (r.reduced (2).withTrimmedTop (busy ? 4 : 2));
}
