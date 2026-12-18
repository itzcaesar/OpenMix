#include "ui/MediaPlayerPanel.h"
#include "creator/Soundboard.h"
#include "creator/StreamResolver.h"
#include "app/AppSettings.h"
#include <cmath>

namespace
{
    // Icon-only transport buttons: the text stays as the accessible name.
    void setGlyph (juce::TextButton& b, const char* glyph, const juce::String& name)
    {
        b.getProperties().set ("glyph", glyph);
        b.setButtonText (name);
        b.setTitle (name);
        b.setTooltip (name);
    }

    void showRepeatMode (juce::TextButton& b, int rep)
    {
        setGlyph (b, rep == MediaPlayer::RepeatTrack ? "repeat1" : "repeat",
                  rep == MediaPlayer::RepeatTrack    ? "Repeat: this track. Click to turn repeat off."
                  : rep == MediaPlayer::RepeatPlaylist ? "Repeat: whole playlist. Click to repeat this track."
                                                       : "Repeat: off. Click to repeat the whole playlist.");
        b.setToggleState (rep != MediaPlayer::RepeatOff, juce::dontSendNotification);
    }

    juce::String previewQualityTag (int q)
    {
        switch (q)
        {
            case MediaPlayer::PreviewLow360:  return "360p";
            case MediaPlayer::PreviewMed480:  return "480p";
            case MediaPlayer::PreviewHigh720: return "720p";
            case MediaPlayer::PreviewFull:    return "Full";
            case MediaPlayer::PreviewAuto:
            default:                          return "Auto";
        }
    }

    juce::String formatSec (double s)
    {
        if (! std::isfinite (s) || s < 0.0) s = 0.0;
        const int total = (int) std::floor (s);
        const int hrs = total / 3600;
        const int mins = (total % 3600) / 60;
        const int secs = total % 60;
        if (hrs > 0)
            return juce::String::formatted ("%d:%02d:%02d", hrs, mins, secs);
        return juce::String::formatted ("%d:%02d", mins, secs);
    }

    juce::String formatPreciseSec (double s)
    {
        if (! std::isfinite (s) || s < 0.0) s = 0.0;
        const int mins = (int) (s / 60.0);
        const double rem = s - (double) mins * 60.0;
        return juce::String (mins) + ":" + (rem < 10.0 ? "0" : "") + juce::String (rem, 2);
    }

    void drawStagePicture (juce::Graphics& g, juce::Rectangle<int> bounds,
                           const juce::Image& vidFrame, const MediaPlayer::Track* track,
                           const MediaPlayer& player, bool hovered)
    {
        const auto& t = Theme::p();
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (bounds.toFloat(), 6.0f);

        auto inner = bounds.reduced (1);
        if (vidFrame.isValid())
        {
            const float sx = (float) inner.getWidth();
            const float sy = (float) inner.getHeight();
            const float iw = (float) vidFrame.getWidth();
            const float ih = (float) vidFrame.getHeight();
            const float scale = juce::jmin (sx / juce::jmax (1.0f, iw), sy / juce::jmax (1.0f, ih));
            const auto dst = juce::Rectangle<float> (iw * scale, ih * scale).withCentre (inner.getCentre().toFloat());
            g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
            g.drawImage (vidFrame, dst);
        }
        else if (track != nullptr)
        {
            if (track->artwork.isValid() && inner.getHeight() >= 90)
            {
                auto artRegion = inner.withTrimmedBottom (44).reduced (4);
                g.drawImageWithin (track->artwork, artRegion.getX(), artRegion.getY(), artRegion.getWidth(), artRegion.getHeight(),
                                   juce::RectanglePlacement::centred);
            }
            else if (track->artwork.isValid())
            {
                auto artBox = inner.withTrimmedLeft (8).withSizeKeepingCentre (juce::jmin (inner.getHeight() - 12, 72),
                                                                                juce::jmin (inner.getHeight() - 12, 72));
                if (inner.getWidth() > 160)
                    artBox.setX (inner.getX() + 10);
                g.drawImageWithin (track->artwork, artBox.getX(), artBox.getY(), artBox.getWidth(), artBox.getHeight(),
                                   juce::RectanglePlacement::centred);
            }

            // Live 24-band level spectrum visual for audio-only playback.
            auto spec = inner.reduced (12, 10);
            if (track->artwork.isValid() && inner.getHeight() >= 90)
                spec = inner.withTrimmedTop (juce::jmax (0, inner.getHeight() - 44)).reduced (12, 6);
            else if (track->artwork.isValid() && inner.getWidth() > 160)
                spec.removeFromLeft (juce::jmin (inner.getHeight() - 12, 72) + 12);
            const int nBins = MediaPlayer::kSpectrumBins;
            const float bw = (float) spec.getWidth() / (float) nBins;
            for (int b = 0; b < nBins; ++b)
            {
                const float v = juce::jlimit (0.04f, 1.0f, player.getSpectrumBin (b));
                const float bh = v * (float) spec.getHeight();
                juce::Rectangle<float> bar ((float) spec.getX() + (float) b * bw + 1.0f,
                                            (float) spec.getBottom() - bh,
                                            juce::jmax (2.0f, bw - 2.0f), bh);
                g.setColour (t.accent.withAlpha (0.25f + 0.7f * v));
                g.fillRoundedRectangle (bar, 1.5f);
            }
        }
        else
        {
            g.setColour (t.textFaint);
            g.setFont (Theme::ui (12.0f));
            g.drawFittedText ("Drop audio, video, or folders here\nto build your playlist",
                              inner.reduced (10), juce::Justification::centred, 3);
        }

        if (hovered && track != nullptr)
        {
            g.setColour (juce::Colours::black.withAlpha (0.35f));
            g.fillRoundedRectangle (bounds.withTrimmedTop (bounds.getHeight() - 24).toFloat(), 4.0f);
        }
        g.setColour (t.line);
        g.drawRoundedRectangle (bounds.toFloat().reduced (0.5f), 6.0f, 1.0f);
    }
}

//==============================================================================
// Scrubbable mini-waveform bar with active trim window, section cues, and live video scrub preview.
class MediaPlayerPanel::MiniWaveform : public juce::Component
{
public:
    explicit MiniWaveform (MediaPlayer& mp) : player (mp)
    {
        setRepaintsOnMouseActivity (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    std::function<void()> onInteraction;

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::p();
        const auto area = getLocalBounds().toFloat();
        g.setColour (t.well);
        g.fillRoundedRectangle (area, 4.0f);

        const auto tr = player.getActiveTrack();
        const double dur = tr.has_value() ? tr->durationSec : 0.0;
        if (! tr.has_value() || dur <= 0.0)
        {
            const auto line = area.reduced (8.0f, 0.0f);
            g.setColour (t.line.withAlpha (0.55f));
            g.drawHorizontalLine ((int) area.getCentreY(), line.getX(), line.getRight());
            g.setColour (t.textFaint);
            g.setFont (Theme::mono (9.5f));
            g.drawText ("0:00", line, juce::Justification::centredRight);
            g.setColour (t.line);
            g.drawRoundedRectangle (area.reduced (0.5f), 4.0f, 1.0f);
            return;
        }

        const double t0 = MediaPlayer::effectiveTrimStart (*tr);
        const double t1 = MediaPlayer::effectiveTrimEnd (*tr);
        const float n0 = (float) (t0 / dur);
        const float n1 = (float) (t1 / dur);
        const double pos = dragging ? scrubSec : player.getPositionSeconds();
        const float playN = (float) juce::jlimit (0.0, 1.0, pos / dur);

        {
            juce::Graphics::ScopedSaveState clipState (g);
            juce::Path clip;
            clip.addRoundedRectangle (area.reduced (1.0f), 3.0f);
            g.reduceClipRegion (clip);

            // Draw section bands.
            for (const auto& s : tr->sections)
            {
                if (s.endSec <= s.startSec) continue;
                const float x0 = area.getX() + (float) (s.startSec / dur) * area.getWidth();
                const float x1 = area.getX() + (float) (s.endSec / dur) * area.getWidth();
                const auto col = juce::Colour (s.colourArgb);
                g.setColour (col.withAlpha (s.action == MediaPlayer::SectionAutoSkip ? 0.10f : 0.16f));
                g.fillRect (x0, area.getY() + 1.0f, juce::jmax (2.0f, x1 - x0), area.getHeight() - 2.0f);
            }

            // Waveform bars (inset cleanly inside border).
            const auto inner = area.reduced (3.0f, 3.0f);
            const int bars = juce::jmax (20, (int) (inner.getWidth() / 3.0f));
            const float cy = inner.getCentreY();
            const float halfH = inner.getHeight() * 0.5f;
            const bool hasPeaks = tr->minPeaks.size() == MediaPlayer::kPeakBuckets;
            for (int i = 0; i < bars; ++i)
            {
                const float u = ((float) i + 0.5f) / (float) bars;
                float amp = 0.25f;
                if (hasPeaks)
                {
                    const int b = juce::jlimit (0, MediaPlayer::kPeakBuckets - 1, (int) (u * (float) MediaPlayer::kPeakBuckets));
                    amp = juce::jlimit (0.08f, 1.0f, juce::jmax (std::abs (tr->minPeaks[(size_t) b]), std::abs (tr->maxPeaks[(size_t) b])));
                }
                const bool inTrim = (u >= n0 && u <= n1);
                const bool played = (u <= playN && inTrim);
                g.setColour (! inTrim ? t.textFaint.withAlpha (0.22f)
                                      : played ? t.accent : t.textDim.withAlpha (0.55f));
                const float bx = inner.getX() + (float) i * (inner.getWidth() / (float) bars);
                const float h = amp * halfH;
                g.fillRect (bx, cy - h, 2.0f, juce::jmax (2.0f, h * 2.0f));
            }

            // Trim edges & playhead strictly clipped inside border.
            if (MediaPlayer::isTrimmed (*tr))
            {
                g.setColour (t.accent.withAlpha (0.8f));
                g.fillRect (juce::jlimit (area.getX() + 1.5f, area.getRight() - 3.0f, area.getX() + n0 * area.getWidth()), area.getY() + 1.0f, 1.5f, area.getHeight() - 2.0f);
                g.fillRect (juce::jlimit (area.getX() + 1.5f, area.getRight() - 3.0f, area.getX() + n1 * area.getWidth() - 1.5f), area.getY() + 1.0f, 1.5f, area.getHeight() - 2.0f);
            }
            const float px = juce::jlimit (area.getX() + 2.0f, area.getRight() - 2.0f, area.getX() + playN * area.getWidth());
            g.setColour (t.text);
            g.fillRect (px - 1.0f, area.getY() + 1.0f, 2.0f, area.getHeight() - 2.0f);
        }

        if (isMouseOverOrDragging())
        {
            const float mx = (float) getMouseXYRelative().x;
            const double hoverSec = juce::jlimit (0.0, dur, (double) (mx / juce::jmax (1.0f, area.getWidth())) * dur);
            const auto tag = formatSec (hoverSec);
            g.setFont (Theme::mono (9.5f));
            const float tw = 40.0f;
            const float tx = juce::jlimit (area.getX() + 2.0f, area.getRight() - tw - 2.0f, mx - tw * 0.5f);
            g.setColour (t.panel.withAlpha (0.92f));
            g.fillRoundedRectangle (tx, area.getY() + 1.0f, tw, 13.0f, 3.0f);
            g.setColour (t.text);
            g.drawText (tag, (int) tx, (int) area.getY() + 1, (int) tw, 13, juce::Justification::centred);
        }

        g.setColour (t.line);
        g.drawRoundedRectangle (area.reduced (0.5f), 4.0f, 1.0f);
    }

    void mouseDown (const juce::MouseEvent& e) override { updateScrub (e, true); }
    void mouseDrag (const juce::MouseEvent& e) override { updateScrub (e, false); }
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (dragging)
        {
            updateScrub (e, false);
            player.seek (scrubSec);
            dragging = false;
            if (onInteraction) onInteraction();
            repaint();
        }
    }

private:
    void updateScrub (const juce::MouseEvent& e, bool start)
    {
        const auto tr = player.getActiveTrack();
        if (! tr.has_value() || tr->durationSec <= 0.0)
            return;
        if (start) dragging = true;
        const double u = juce::jlimit (0.0, 1.0, (double) e.x / (double) juce::jmax (1, getWidth()));
        scrubSec = juce::jlimit (MediaPlayer::effectiveTrimStart (*tr), MediaPlayer::effectiveTrimEnd (*tr), u * tr->durationSec);
        if (tr->hasVideo)
            player.getVideoFrames().seek (scrubSec);
        repaint();
    }

    MediaPlayer& player;
    bool dragging = false;
    double scrubSec = 0.0;
};

//==============================================================================
class MediaPlayerPanel::TrackListModel : public juce::ListBoxModel
{
public:
    explicit TrackListModel (MediaPlayerPanel& o) : owner (o) {}

    juce::uint64 lastRevision = UINT64_MAX;
    juce::String lastQuery, lastPlaylist;
    bool lastQueue = false;

    void sync()
    {
        const auto revision = owner.player.getChangeCounter();
        const auto query = owner.searchEdit.getText();
        const auto playlist = owner.player.getActivePlaylistId();
        if (revision == lastRevision && query == lastQuery && playlist == lastPlaylist
            && lastQueue == owner.viewingQueue) return;
        lastRevision = revision;
        lastQuery = query;
        lastPlaylist = playlist;
        lastQueue = owner.viewingQueue;
        if (owner.viewingQueue)
            items = owner.player.getUpNextTracks (100);
        else
            items = owner.player.getTracksForPlaylist (playlist, query);
    }

    int getNumRows() override { return (int) items.size(); }

    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, (int) items.size()))
            return;
        const auto& t = Theme::p();
        const auto& tr = items[(size_t) row];
        const bool isActive = tr.id == owner.player.getActiveTrackId();

        auto r = juce::Rectangle<int> (0, 0, w, h).reduced (2, 1);
        g.setColour (isActive ? t.accent.withAlpha (0.16f)
                              : selected ? t.selBg : (row % 2 == 0 ? t.panel : t.panel.brighter (0.02f)));
        g.fillRoundedRectangle (r.toFloat(), 4.0f);
        if (isActive)
        {
            g.setColour (t.accent);
            g.fillRoundedRectangle ((float) r.getX(), (float) r.getY() + 4.0f, 3.0f, (float) r.getHeight() - 8.0f, 1.5f);
        }

        auto inner = r.reduced (8, 3);
        const int durW = 46;
        auto right = inner.removeFromRight (durW);
        g.setFont (Theme::mono (10.5f));
        g.setColour (isActive ? t.accent : t.textDim);
        const juce::String durTxt = tr.missing ? "MISS"
                                  : (tr.isStreamUrl && tr.durationSec <= 0.0) ? "LIVE"
                                  : formatSec (MediaPlayer::effectiveDuration (tr));
        g.drawText (durTxt, right, juce::Justification::centredRight);

        // Status chips on right before duration.
        if (tr.isStreamUrl)
        {
            auto badge = inner.removeFromRight (34).reduced (1, 8);
            g.setColour (t.meterLow.withAlpha (0.22f));
            g.fillRoundedRectangle (badge.toFloat(), 3.0f);
            g.setColour (t.meterLow);
            g.setFont (Theme::mono (8.5f));
            g.drawText ("URL", badge, juce::Justification::centred);
        }
        else if (tr.bpm > 0.0)
        {
            auto badge = inner.removeFromRight (36).reduced (1, 8);
            g.setColour (t.raised);
            g.fillRoundedRectangle (badge.toFloat(), 3.0f);
            g.setColour (t.textDim);
            g.setFont (Theme::mono (8.5f));
            g.drawText (juce::String (juce::roundToInt (tr.bpm)), badge, juce::Justification::centred);
        }
        if (tr.hasVideo)
        {
            auto badge = inner.removeFromRight (32).reduced (1, 8);
            g.setColour (t.raised);
            g.fillRoundedRectangle (badge.toFloat(), 3.0f);
            g.setColour (t.accent);
            g.setFont (Theme::mono (8.5f));
            g.drawText ("VID", badge, juce::Justification::centred);
        }
        if (MediaPlayer::isTrimmed (tr) || std::abs (tr.speed - 1.0f) > 0.02f || std::abs (tr.pitchSemitones) > 0.1f)
        {
            auto badge = inner.removeFromRight (24).reduced (1, 8);
            g.setColour (t.selBg);
            g.fillRoundedRectangle (badge.toFloat(), 3.0f);
            g.setColour (t.textDim);
            g.setFont (Theme::mono (8.5f));
            g.drawText ("FX", badge, juce::Justification::centred);
        }

        // Track title + artist.
        auto titleRow = inner.removeFromTop (16);
        g.setColour (tr.missing ? t.mute : isActive ? t.accent : t.text);
        g.setFont (Theme::ui (12.0f, isActive));
        g.drawText ((tr.liked ? juce::String ("* ") : juce::String()) + tr.title,
                    titleRow, juce::Justification::centredLeft, true);

        g.setColour (t.textFaint);
        g.setFont (Theme::ui (10.5f));
        g.drawText (tr.artist.isNotEmpty() ? tr.artist : tr.file.getFileName(),
                    inner, juce::Justification::centredLeft, true);
    }

    void listBoxItemClicked (int row, const juce::MouseEvent& e) override
    {
        if (! juce::isPositiveAndBelow (row, (int) items.size()))
            return;
        if (e.mods.isPopupMenu())
            owner.showTrackContextMenu (items[(size_t) row], row);
    }

    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override
    {
        if (! juce::isPositiveAndBelow (row, (int) items.size()))
            return;
        owner.player.playTrack (items[(size_t) row].id);
        if (owner.onChanged) owner.onChanged();
    }

    juce::var getDragSourceDescription (const juce::SparseSet<int>& rows) override
    {
        if (rows.isEmpty() || ! juce::isPositiveAndBelow (rows[0], (int) items.size()))
            return {};
        return juce::var ("omx_track:" + juce::String (rows[0]) + ":" + items[(size_t) rows[0]].id);
    }

    std::vector<MediaPlayer::Track> items;

private:
    MediaPlayerPanel& owner;
};

class MediaPlayerPanel::DraggableTrackList final : public juce::ListBox,
                                                   public juce::DragAndDropTarget
{
public:
    DraggableTrackList (MediaPlayerPanel& o, TrackListModel& m)
        : juce::ListBox ("Tracks", &m), owner (o), model (m) {}

    bool isInterestedInDragSource (const SourceDetails& d) override
    {
        return parseDragRow (d.description) >= 0 && canReorder();
    }

    void itemDragEnter (const SourceDetails& d) override { updateDropRow (d.localPosition.y); }
    void itemDragMove (const SourceDetails& d) override  { updateDropRow (d.localPosition.y); }

    void itemDragExit (const SourceDetails&) override
    {
        dropInsertRow = -1;
        repaint();
    }

    void itemDropped (const SourceDetails& d) override
    {
        const int fromRow = parseDragRow (d.description);
        const int insertRow = dropInsertRow;
        dropInsertRow = -1;
        repaint();
        if (! canReorder() || insertRow < 0)
            return;
        const int toRow = insertRow > fromRow ? insertRow - 1 : insertRow;
        if (fromRow == toRow || ! juce::isPositiveAndBelow (fromRow, model.getNumRows())
            || ! juce::isPositiveAndBelow (toRow, model.getNumRows()))
            return;

        if (owner.viewingQueue)
        {
            // Rows past the manual queue are upcoming playlist tracks: dragging one queues it at the drop point.
            const int qSize = (int) owner.player.getManualQueue().size();
            if (fromRow < qSize)
                owner.player.moveQueueItem (fromRow, juce::jmin (toRow, qSize - 1));
            else
            {
                owner.player.enqueueTrack (model.items[(size_t) fromRow].id, false);
                owner.player.moveQueueItem (qSize, juce::jmin (toRow, qSize));
            }
        }
        else
            owner.player.moveTrackInPlaylist (owner.player.getActivePlaylistId(), fromRow, toRow);

        if (owner.onChanged) owner.onChanged();
        owner.refresh();
        selectRow (toRow);
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        if (dropInsertRow < 0)
            return;
        const int viewY = getViewport() != nullptr ? getViewport()->getViewPositionY() : 0;
        const int y = dropInsertRow * getRowHeight() - viewY;
        const auto& t = Theme::p();
        g.setColour (t.accent);
        g.fillRect (6, juce::jlimit (1, juce::jmax (1, getHeight() - 3), y - 1), getWidth() - 12, 2);
        g.fillEllipse (4.0f, (float) juce::jlimit (0, juce::jmax (0, getHeight() - 6), y - 3), 6.0f, 6.0f);
    }

private:
    static int parseDragRow (const juce::var& d)
    {
        const auto s = d.toString();
        if (! s.startsWith ("omx_track:"))
            return -1;
        const auto rest = s.fromFirstOccurrenceOf ("omx_track:", false, false);
        const auto rowStr = rest.upToFirstOccurrenceOf (":", false, false);
        return rowStr.isEmpty() ? -1 : rowStr.getIntValue();
    }

    bool canReorder() const
    {
        if (owner.viewingQueue)
            return true;
        const auto pl = owner.player.getActivePlaylistId();
        return owner.searchEdit.getText().isEmpty()
            && pl != MediaPlayer::kAllPlaylistId
            && pl != MediaPlayer::kFavoritesPlaylistId
            && pl != MediaPlayer::kVideosPlaylistId;
    }

    void updateDropRow (int localY)
    {
        const int viewY = getViewport() != nullptr ? getViewport()->getViewPositionY() : 0;
        const int rh = juce::jmax (1, getRowHeight());
        const int next = juce::jlimit (0, model.getNumRows(), (localY + viewY + rh / 2) / rh);
        if (next != dropInsertRow)
        {
            dropInsertRow = next;
            repaint();
        }
    }

    MediaPlayerPanel& owner;
    TrackListModel& model;
    int dropInsertRow = -1;
};

//==============================================================================
// Full Video + Zoomable Waveform Trim, Fade, Speed/Pitch, and Section Editor.
class MediaPlayerPanel::EditorContent : public juce::Component,
                                        private juce::Timer
{
public:
    EditorContent (MixerEngine& eng, MediaPlayer& mp, const juce::String& tid,
                   std::function<void()> onEdit, std::function<void()> onSbChanged)
        : engine (eng), player (mp), trackId (tid), onModified (std::move (onEdit)),
          onSoundboardChanged (std::move (onSbChanged))
    {
        setWantsKeyboardFocus (true);
        video.setMaxDisplayWidth (960);
        if (const auto tr = player.getTrack (trackId); tr.has_value() && tr->hasVideo)
            video.open (tr->file);

        addAndMakeVisible (playBtn);
        addAndMakeVisible (snapBtn);
        addAndMakeVisible (varispeedBtn);
        addAndMakeVisible (normBtn);
        addAndMakeVisible (abSetABtn);
        addAndMakeVisible (abSetBBtn);
        addAndMakeVisible (abClearBtn);
        addAndMakeVisible (sendPadBtn);
        addAndMakeVisible (exportBtn);
        addAndMakeVisible (splitBtn);
        addAndMakeVisible (resetBtn);

        makeLamp (playBtn, "key");
        playBtn.setClickingTogglesState (false);
        makeLamp (snapBtn, "key");
        makeLamp (varispeedBtn, "key");
        snapBtn.setClickingTogglesState (true);
        snapBtn.setToggleState (true, juce::dontSendNotification);
        varispeedBtn.setClickingTogglesState (true);
        abSetABtn.setTooltip ("Set loop start point A at current playhead.");
        abSetBBtn.setTooltip ("Set loop end point B at current playhead.");
        abClearBtn.setTooltip ("Clear A-B loop points.");

        playBtn.onClick = [this]
        {
            if (player.getActiveTrackId() != trackId)
                player.playTrack (trackId);
            else
                player.togglePlayPause();
        };

        auto curEditPos = [this] (const MediaPlayer::Track& cur)
        {
            return player.getActiveTrackId() == trackId
                ? player.getPositionSeconds()
                : (scrubPreviewSec > 0.0 ? scrubPreviewSec : MediaPlayer::effectiveTrimStart (cur));
        };
        abSetABtn.onClick = [this, curEditPos]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || cur->durationSec <= 0.1) return;
            const double p = curEditPos (*cur);
            const double b = (cur->abLoopB > p + 0.1) ? cur->abLoopB : MediaPlayer::effectiveTrimEnd (*cur);
            player.setTrackAbLoop (trackId, p, b);
            notifyEdit();
            repaint (waveArea);
        };
        abSetBBtn.onClick = [this, curEditPos]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || cur->durationSec <= 0.1) return;
            const double p = curEditPos (*cur);
            const double a = (cur->abLoopA >= 0.0 && cur->abLoopA < p - 0.1) ? cur->abLoopA : MediaPlayer::effectiveTrimStart (*cur);
            if (p > a + 0.1)
            {
                player.setTrackAbLoop (trackId, a, p);
                notifyEdit();
                repaint (waveArea);
            }
        };
        abClearBtn.onClick = [this]
        {
            player.setTrackAbLoop (trackId, -1.0, -1.0);
            notifyEdit();
            repaint (waveArea);
        };

        auto configSlider = [this] (DbSlider& s, double lo, double hi, double step, double val, const juce::String& suf)
        {
            s.setSliderStyle (juce::Slider::LinearHorizontal);
            s.setTextBoxStyle (juce::Slider::TextBoxRight, false, 62, 22);
            s.setRange (lo, hi, step);
            s.setValue (val, juce::dontSendNotification);
            s.setTextValueSuffix (suf);
            addAndMakeVisible (s);
        };

        const auto tr = player.getTrack (trackId);
        configSlider (gainSlider,   -24.0, 12.0,  0.1, tr ? tr->gainDb : 0.0,         " dB");
        configSlider (speedSlider,   0.25, 2.0,   0.01, tr ? tr->speed : 1.0,         " x");
        configSlider (pitchSlider, -12.0, 12.0,  0.1, tr ? tr->pitchSemitones : 0.0, " st");
        configSlider (fadeInSlider,  0.0, 10000.0, 10.0, tr ? tr->fadeInMs : 0.0,     " ms");
        configSlider (fadeOutSlider, 0.0, 10000.0, 10.0, tr ? tr->fadeOutMs : 0.0,    " ms");
        varispeedBtn.setToggleState (tr && tr->linkPitchToSpeed, juce::dontSendNotification);

        fadeCurveBox.addItem ("Fade: S-Curve", MediaPlayer::FadeSCurve + 1);
        fadeCurveBox.addItem ("Fade: Linear",  MediaPlayer::FadeLinear + 1);
        fadeCurveBox.addItem ("Fade: Equal-Power", MediaPlayer::FadeLog + 1);
        fadeCurveBox.setSelectedId ((tr ? tr->fadeCurve : MediaPlayer::FadeSCurve) + 1, juce::dontSendNotification);
        addAndMakeVisible (fadeCurveBox);

        gainSlider.onValueChange    = [this] { player.setTrackGain (trackId, (float) gainSlider.getValue()); notifyEdit(); };
        speedSlider.onValueChange   = [this] { syncSpeedPitch(); };
        pitchSlider.onValueChange   = [this] { syncSpeedPitch(); };
        varispeedBtn.onClick        = [this] { syncSpeedPitch(); };
        fadeInSlider.onValueChange  = [this] { syncFades(); };
        fadeOutSlider.onValueChange = [this] { syncFades(); };
        fadeCurveBox.onChange       = [this] { syncFades(); };

        normBtn.onClick = [this]
        {
            const float g = player.normalizeTrack (trackId, -14.0f);
            gainSlider.setValue (g, juce::dontSendNotification);
            notifyEdit();
        };

        resetBtn.onClick = [this]
        {
            const auto cur = player.getTrack (trackId);
            if (! cur) return;
            player.setTrackTrim (trackId, 0.0, 0.0);
            player.setTrackFades (trackId, 0.0f, 0.0f, MediaPlayer::FadeSCurve);
            player.setTrackGain (trackId, 0.0f);
            player.setTrackSpeedPitch (trackId, 1.0f, 0.0f, false);
            player.setTrackAbLoop (trackId, -1.0, -1.0);
            gainSlider.setValue (0.0, juce::dontSendNotification);
            speedSlider.setValue (1.0, juce::dontSendNotification);
            pitchSlider.setValue (0.0, juce::dontSendNotification);
            fadeInSlider.setValue (0.0, juce::dontSendNotification);
            fadeOutSlider.setValue (0.0, juce::dontSendNotification);
            varispeedBtn.setToggleState (false, juce::dontSendNotification);
            fadeCurveBox.setSelectedId (MediaPlayer::FadeSCurve + 1, juce::dontSendNotification);
            notifyEdit();
            repaint();
        };

        // Sections management.
        addSectionBtn.onClick = [this]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || cur->durationSec <= 0.1) return;
            auto secs = cur->sections;
            const double pos = player.getActiveTrackId() == trackId ? player.getPositionSeconds()
                                                                    : MediaPlayer::effectiveTrimStart (*cur);
            MediaPlayer::Section s;
            s.name = "Section " + juce::String ((int) secs.size() + 1);
            s.startSec = juce::jlimit (0.0, juce::jmax (0.0, cur->durationSec - 0.5), pos);
            s.endSec   = juce::jmin (cur->durationSec, s.startSec + juce::jmin (15.0, cur->durationSec * 0.2));
            s.colourArgb = MediaPlayer::sectionAccents[secs.size() % 8];
            secs.push_back (s);
            player.setTrackSections (trackId, secs);
            selectedSection = (int) secs.size() - 1;
            rebuildSectionCombo();
            notifyEdit();
            repaint();
        };
        delSectionBtn.onClick = [this]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || ! juce::isPositiveAndBelow (selectedSection, (int) cur->sections.size())) return;
            auto secs = cur->sections;
            secs.erase (secs.begin() + selectedSection);
            player.setTrackSections (trackId, secs);
            selectedSection = juce::jlimit (-1, (int) secs.size() - 1, selectedSection);
            rebuildSectionCombo();
            notifyEdit();
            repaint();
        };
        sectionCombo.onChange = [this]
        {
            selectedSection = sectionCombo.getSelectedId() - 1;
            syncSectionControls();
            const auto cur = player.getTrack (trackId);
            if (cur && juce::isPositiveAndBelow (selectedSection, (int) cur->sections.size()))
            {
                const double jumpSec = juce::jlimit (MediaPlayer::effectiveTrimStart (*cur),
                                                     MediaPlayer::effectiveTrimEnd (*cur),
                                                     cur->sections[(size_t) selectedSection].startSec);
                scrubPreviewSec = jumpSec;
                if (player.getActiveTrackId() == trackId)
                    player.seek (jumpSec);
                if (cur->hasVideo)
                    video.seek (jumpSec);
                repaint (waveArea);
            }
        };
        sectionActionBox.addItem ("Action: Normal", 1);
        sectionActionBox.addItem ("Action: Auto-Skip", 2);
        sectionActionBox.addItem ("Action: Loop", 3);
        sectionActionBox.onChange = [this]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || ! juce::isPositiveAndBelow (selectedSection, (int) cur->sections.size())) return;
            auto secs = cur->sections;
            secs[(size_t) selectedSection].action = sectionActionBox.getSelectedId() - 1;
            player.setTrackSections (trackId, secs);
            notifyEdit();
            repaint();
        };
        secSpeedSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        secSpeedSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 54, 22);
        secSpeedSlider.setRange (0.25, 2.0, 0.05);
        secSpeedSlider.setTextValueSuffix (" x");
        secSpeedSlider.onValueChange = [this]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || ! juce::isPositiveAndBelow (selectedSection, (int) cur->sections.size())) return;
            auto secs = cur->sections;
            secs[(size_t) selectedSection].speed = (float) secSpeedSlider.getValue();
            player.setTrackSections (trackId, secs);
            notifyEdit();
        };

        secPitchSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        secPitchSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 54, 22);
        secPitchSlider.setRange (-12.0, 12.0, 0.5);
        secPitchSlider.setTextValueSuffix (" st");
        secPitchSlider.onValueChange = [this]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || ! juce::isPositiveAndBelow (selectedSection, (int) cur->sections.size())) return;
            auto secs = cur->sections;
            secs[(size_t) selectedSection].pitchSemitones = (float) secPitchSlider.getValue();
            player.setTrackSections (trackId, secs);
            notifyEdit();
        };

        secGainSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        secGainSlider.setTextBoxStyle (juce::Slider::TextBoxRight, false, 54, 22);
        secGainSlider.setRange (-12.0, 12.0, 0.5);
        secGainSlider.setTextValueSuffix (" dB");
        secGainSlider.onValueChange = [this]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || ! juce::isPositiveAndBelow (selectedSection, (int) cur->sections.size())) return;
            auto secs = cur->sections;
            secs[(size_t) selectedSection].gainDb = (float) secGainSlider.getValue();
            player.setTrackSections (trackId, secs);
            notifyEdit();
        };

        secNameEdit.setFont (Theme::ui (12.0f));
        secNameEdit.setTextToShowWhenEmpty ("Section name", Theme::p().textFaint);
        secNameEdit.onReturnKey = secNameEdit.onFocusLost = [this]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || ! juce::isPositiveAndBelow (selectedSection, (int) cur->sections.size())) return;
            const auto nextName = secNameEdit.getText().trim();
            if (nextName.isEmpty() || nextName == cur->sections[(size_t) selectedSection].name)
                return;
            auto secs = cur->sections;
            secs[(size_t) selectedSection].name = nextName;
            player.setTrackSections (trackId, secs);
            rebuildSectionCombo();
            notifyEdit();
            repaint (waveArea);
        };

        secColourBtn.setTooltip ("Cycle section marker colour.");
        secColourBtn.onClick = [this]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || ! juce::isPositiveAndBelow (selectedSection, (int) cur->sections.size())) return;
            auto secs = cur->sections;
            auto& col = secs[(size_t) selectedSection].colourArgb;
            int idx = 0;
            for (int k = 0; k < 8; ++k)
                if (MediaPlayer::sectionAccents[k] == col) { idx = (k + 1) % 8; break; }
            col = MediaPlayer::sectionAccents[idx];
            player.setTrackSections (trackId, secs);
            syncSectionControls();
            notifyEdit();
            repaint (waveArea);
        };

        for (auto* c : std::initializer_list<juce::Component*> {
                &addSectionBtn, &delSectionBtn, &sectionCombo, &sectionActionBox,
                &secNameEdit, &secColourBtn, &secSpeedSlider, &secPitchSlider, &secGainSlider })
            addAndMakeVisible (c);

        splitBtn.onClick = [this]
        {
            const int created = player.splitTrackBySections (trackId);
            if (created > 0)
                notifyEdit();
        };

        sendPadBtn.onClick = [this]
        {
            juce::PopupMenu m;
            m.addSectionHeader ("Send trimmed slice (<= 60 s) to pad");
            auto& sb = engine.getSoundboard();
            for (int p = 0; p < Soundboard::numPads; ++p)
            {
                if (p > 0 && p % Soundboard::padsPerPage == 0)
                    m.addColumnBreak();
                const auto info = sb.getPadInfo (p);
                const char pgName = (char) ('A' + p / Soundboard::padsPerPage);
                const int slot = (p % Soundboard::padsPerPage + 1) % 10;
                const auto label = juce::String::charToString (pgName) + juce::String (slot)
                                 + (info.name.isNotEmpty() ? (" - " + info.name) : juce::String (" (empty)"));
                m.addItem (label, [this, p]
                {
                    if (auto cur = player.getTrack (trackId))
                    {
                        juce::String err;
                        if (player.sendSliceToSoundboard (trackId, MediaPlayer::effectiveTrimStart (*cur),
                                                          MediaPlayer::effectiveTrimEnd (*cur),
                                                          engine.getSoundboard(), p, err))
                        {
                            if (onSoundboardChanged) onSoundboardChanged();
                        }
                    }
                });
            }
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (sendPadBtn));
        };

        exportBtn.setTooltip ("Bounce edited track (trim, fades, gain, pitch/speed, sections) to WAV or FLAC.");
        exportBtn.onClick = [this]
        {
            auto cur = player.getTrack (trackId);
            if (! cur || cur->isStreamUrl) return;
            const auto baseName = juce::File::createLegalFileName (cur->title.isNotEmpty() ? cur->title : "export");
            const auto defOut = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                    .getChildFile (baseName + "_edited.wav");
            exportChooser = std::make_unique<juce::FileChooser> ("Export Edited Track (WAV or FLAC)", defOut, "*.wav;*.flac");
            exportChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                            | juce::FileBrowserComponent::warnAboutOverwriting,
                [this] (const juce::FileChooser& ch)
                {
                    const auto f = ch.getResult();
                    if (f == juce::File()) return;
                    const bool isFlac = f.hasFileExtension (".flac");
                    exportBtn.setEnabled (false);
                    exportBtn.setButtonText ("Exporting...");
                    juce::Component::SafePointer<EditorContent> safe (this);
                    player.exportEditedTrack (trackId, f, isFlac, nullptr,
                        [safe] (juce::File saved, juce::String err)
                        {
                            if (safe == nullptr) return;
                            safe->exportBtn.setEnabled (true);
                            safe->exportBtn.setButtonText ("Export...");
                            if (saved == juce::File())
                                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Export failed", err);
                            else
                                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Export complete",
                                    "Saved edited mixdown to:\n" + saved.getFullPathName());
                        });
                });
        };

        rebuildSectionCombo();
        startTimerHz (30);
    }

    ~EditorContent() override { video.close(); }

    void lookAndFeelChanged() override
    {
        const auto& t = Theme::p();
        secNameEdit.setColour (juce::TextEditor::backgroundColourId, t.well);
        secNameEdit.setColour (juce::TextEditor::textColourId, t.text);
        secNameEdit.setColour (juce::TextEditor::outlineColourId, t.line);
        secNameEdit.setColour (juce::TextEditor::focusedOutlineColourId, t.accent);
        secNameEdit.applyColourToAllText (t.text);
        secNameEdit.setTextToShowWhenEmpty ("Section name", t.textFaint);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::p();
        g.fillAll (t.window);

        const auto tr = player.getTrack (trackId);
        if (tr.has_value() && tr->hasVideo && ! videoArea.isEmpty())
            drawStagePicture (g, videoArea, video.getFrame(), &(*tr), player, false);

        // Waveform background & active trim regions.
        g.setColour (t.well);
        g.fillRoundedRectangle (waveArea.toFloat(), 6.0f);
        if (tr.has_value() && tr->durationSec > 0.0)
        {
            const double dur = tr->durationSec;
            const double viewSpan = dur / zoomFactor;
            const double viewStart = juce::jlimit (0.0, juce::jmax (0.0, dur - viewSpan), viewOffsetSec);
            const double viewEnd = viewStart + viewSpan;
            auto xFor = [&] (double sec) -> float
            {
                return (float) waveArea.getX() + (float) ((sec - viewStart) / viewSpan) * (float) waveArea.getWidth();
            };

            const double t0 = MediaPlayer::effectiveTrimStart (*tr);
            const double t1 = MediaPlayer::effectiveTrimEnd (*tr);

            // Sections.
            for (int si = 0; si < (int) tr->sections.size(); ++si)
            {
                const auto& s = tr->sections[(size_t) si];
                if (s.endSec <= viewStart || s.startSec >= viewEnd) continue;
                const float x0 = juce::jmax ((float) waveArea.getX(), xFor (s.startSec));
                const float x1 = juce::jmin ((float) waveArea.getRight(), xFor (s.endSec));
                const auto col = juce::Colour (s.colourArgb);
                g.setColour (col.withAlpha (si == selectedSection ? 0.25f : 0.14f));
                g.fillRect (x0, (float) waveArea.getY(), x1 - x0, (float) waveArea.getHeight());
                g.setColour (col);
                g.drawRect (x0, (float) waveArea.getY(), juce::jmax (2.0f, x1 - x0), 16.0f, 1.0f);
                g.setFont (Theme::ui (10.0f, true));
                g.drawText (s.name + (s.action == MediaPlayer::SectionAutoSkip ? " [SKIP]" : s.action == MediaPlayer::SectionLoop ? " [LOOP]" : ""),
                            (int) x0 + 4, waveArea.getY() + 1, juce::jmax (20, (int) (x1 - x0) - 8), 14, juce::Justification::centredLeft, true);
            }

            // Peaks.
            const int nBars = juce::jmax (40, waveArea.getWidth() / 2);
            const float cy = (float) waveArea.getCentreY();
            const float halfH = (float) (waveArea.getHeight() - 28) * 0.5f;
            const bool hasPeaks = tr->minPeaks.size() == MediaPlayer::kPeakBuckets;
            for (int i = 0; i < nBars; ++i)
            {
                const double sec = viewStart + (((double) i + 0.5) / (double) nBars) * viewSpan;
                const float u = (float) (sec / dur);
                float mn = -0.15f, mx = 0.15f;
                if (hasPeaks)
                {
                    const int b = juce::jlimit (0, MediaPlayer::kPeakBuckets - 1, (int) (u * (float) MediaPlayer::kPeakBuckets));
                    mn = tr->minPeaks[(size_t) b];
                    mx = tr->maxPeaks[(size_t) b];
                }
                const bool inside = (sec >= t0 && sec <= t1);
                g.setColour (inside ? t.accent.withAlpha (0.85f) : t.textFaint.withAlpha (0.28f));
                const float bx = (float) waveArea.getX() + ((float) i / (float) nBars) * (float) waveArea.getWidth();
                const float topY = cy - mx * halfH;
                const float botY = cy - mn * halfH;
                g.fillRect (bx, topY, 1.6f, juce::jmax (2.0f, botY - topY));
            }

            // Trim markers (IN / OUT) & Fade curves.
            const float ix = xFor (t0);
            const float ox = xFor (t1);
            if (ix > (float) waveArea.getX())
            {
                g.setColour (juce::Colours::black.withAlpha (0.45f));
                g.fillRect ((float) waveArea.getX(), (float) waveArea.getY(), ix - (float) waveArea.getX(), (float) waveArea.getHeight());
            }
            if (ox < (float) waveArea.getRight())
            {
                g.setColour (juce::Colours::black.withAlpha (0.45f));
                g.fillRect (ox, (float) waveArea.getY(), (float) waveArea.getRight() - ox, (float) waveArea.getHeight());
            }

            if (tr->fadeInMs > 10.0f)
            {
                const float fx = xFor (juce::jmin (t1, t0 + tr->fadeInMs * 0.001));
                g.setColour (t.text.withAlpha (0.75f));
                g.drawLine (ix, (float) waveArea.getBottom(), fx, (float) waveArea.getY() + 18.0f, 1.6f);
            }
            if (tr->fadeOutMs > 10.0f)
            {
                const float fx = xFor (juce::jmax (t0, t1 - tr->fadeOutMs * 0.001));
                g.setColour (t.text.withAlpha (0.75f));
                g.drawLine (fx, (float) waveArea.getY() + 18.0f, ox, (float) waveArea.getBottom(), 1.6f);
            }

            auto drawHandle = [&] (float hx, const juce::String& lbl)
            {
                if (hx < (float) waveArea.getX() - 4.0f || hx > (float) waveArea.getRight() + 4.0f) return;
                g.setColour (t.accent);
                g.fillRect (hx - 1.0f, (float) waveArea.getY(), 2.0f, (float) waveArea.getHeight());
                g.fillRoundedRectangle (hx - 14.0f, (float) waveArea.getBottom() - 16.0f, 28.0f, 15.0f, 3.0f);
                g.setColour (t.onAccent);
                g.setFont (Theme::mono (9.0f));
                g.drawText (lbl, (int) (hx - 14.0f), waveArea.getBottom() - 16, 28, 15, juce::Justification::centred);
            };
            drawHandle (ix, "IN");
            drawHandle (ox, "OUT");

            // A-B Loop bracket & markers.
            if (tr->abLoopA >= 0.0 && tr->abLoopB > tr->abLoopA + 0.05)
            {
                const float ax = juce::jlimit ((float) waveArea.getX(), (float) waveArea.getRight(), xFor (tr->abLoopA));
                const float bx = juce::jlimit ((float) waveArea.getX(), (float) waveArea.getRight(), xFor (tr->abLoopB));
                if (bx > ax + 1.0f)
                {
                    g.setColour (juce::Colours::gold.withAlpha (0.14f));
                    g.fillRect (ax, (float) waveArea.getY(), bx - ax, (float) waveArea.getHeight());
                    g.setColour (juce::Colours::gold);
                    g.fillRect (ax, (float) waveArea.getY(), bx - ax, 2.5f);
                    g.setFont (Theme::mono (9.0f));
                    g.drawText ("A", (int) ax - 7, waveArea.getY() + 3, 14, 12, juce::Justification::centred);
                    g.drawText ("B", (int) bx - 7, waveArea.getY() + 3, 14, 12, juce::Justification::centred);
                }
            }

            // Hot Cues (C1..C4) markers on waveform.
            for (int c = 0; c < 4; ++c)
            {
                const double cue = tr->hotCues[(size_t) c];
                if (cue < 0.0) continue;
                const float cx = xFor (cue);
                if (cx < (float) waveArea.getX() || cx > (float) waveArea.getRight()) continue;
                g.setColour (t.accent);
                g.fillRect (cx - 0.75f, (float) waveArea.getY(), 1.5f, (float) waveArea.getHeight());
                g.fillRoundedRectangle (cx - 10.0f, (float) waveArea.getY() + 18.0f, 20.0f, 13.0f, 3.0f);
                g.setColour (t.onAccent);
                g.setFont (Theme::mono (8.5f));
                g.drawText ("C" + juce::String (c + 1), (int) cx - 10, waveArea.getY() + 18, 20, 13, juce::Justification::centred);
            }

            // Playhead cursor.
            const double curPlay = player.getActiveTrackId() == trackId ? player.getPositionSeconds() : scrubPreviewSec;
            const float px = xFor (curPlay);
            if (px >= (float) waveArea.getX() && px <= (float) waveArea.getRight())
            {
                g.setColour (t.text);
                g.fillRect (px - 1.0f, (float) waveArea.getY(), 2.0f, (float) waveArea.getHeight());
            }

            // Readout footer under waveform.
            g.setColour (t.textDim);
            g.setFont (Theme::mono (10.5f));
            const auto summary = "In " + formatPreciseSec (t0)
                               + "   Out " + formatPreciseSec (t1)
                               + "   Length " + formatPreciseSec (MediaPlayer::effectiveDuration (*tr))
                               + " (Zoom " + juce::String (zoomFactor, 1) + "x)";
            g.drawText (summary, waveInfoArea, juce::Justification::centredLeft);
        }
        g.setColour (t.line);
        g.drawRoundedRectangle (waveArea.toFloat().reduced (0.5f), 6.0f, 1.0f);

        // Labels next to sliders.
        g.setColour (t.textDim);
        g.setFont (Theme::ui (11.5f));
        auto lbl = [&] (const juce::Rectangle<int>& r, const juce::String& s)
        {
            g.drawText (s, r, juce::Justification::centredLeft);
        };
        lbl (lblGain, "Gain");
        lbl (lblSpeed, "Speed");
        lbl (lblPitch, "Pitch");
        lbl (lblFadeIn, "Fade In");
        lbl (lblFadeOut, "Fade Out");
        lbl (lblSecSpeed, "Sec Spd");
        lbl (lblSecPitch, "Sec Pitch");
        lbl (lblSecGain, "Sec Gain");
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12);
        const auto tr = player.getTrack (trackId);
        if (tr && tr->hasVideo)
        {
            const int vidMaxH = juce::jmax (120, r.getHeight() / 3);
            videoArea = r.removeFromTop (juce::jmin (vidMaxH, (r.getWidth() * 9) / 16));
            r.removeFromTop (8);
        }
        else
            videoArea = {};

        waveArea = r.removeFromTop (136);
        r.removeFromTop (4);
        waveInfoArea = r.removeFromTop (18);
        r.removeFromTop (6);

        auto topBtns = r.removeFromTop (28);
        playBtn.setBounds (topBtns.removeFromLeft (72));      topBtns.removeFromLeft (4);
        snapBtn.setBounds (topBtns.removeFromLeft (64));      topBtns.removeFromLeft (4);
        varispeedBtn.setBounds (topBtns.removeFromLeft (78)); topBtns.removeFromLeft (4);
        normBtn.setBounds (topBtns.removeFromLeft (78));      topBtns.removeFromLeft (4);
        fadeCurveBox.setBounds (topBtns.removeFromLeft (124)); topBtns.removeFromLeft (4);
        abSetABtn.setBounds (topBtns.removeFromLeft (50));    topBtns.removeFromLeft (2);
        abSetBBtn.setBounds (topBtns.removeFromLeft (50));    topBtns.removeFromLeft (2);
        abClearBtn.setBounds (topBtns.removeFromLeft (56));
        resetBtn.setBounds (topBtns.removeFromRight (56));
        topBtns.removeFromRight (4);
        exportBtn.setBounds (topBtns.removeFromRight (72));
        topBtns.removeFromRight (4);
        sendPadBtn.setBounds (topBtns.removeFromRight (114));
        r.removeFromTop (8);

        auto row = r.removeFromTop (24);
        const int half = (row.getWidth() - 12) / 2;
        auto left = row.removeFromLeft (half);
        row.removeFromLeft (12);
        auto right = row;
        lblGain = left.removeFromLeft (64);  gainSlider.setBounds (left);
        lblFadeIn = right.removeFromLeft (64); fadeInSlider.setBounds (right);
        r.removeFromTop (4);

        row = r.removeFromTop (24);
        left = row.removeFromLeft (half);
        row.removeFromLeft (12);
        right = row;
        lblSpeed = left.removeFromLeft (64);   speedSlider.setBounds (left);
        lblFadeOut = right.removeFromLeft (64); fadeOutSlider.setBounds (right);
        r.removeFromTop (4);

        row = r.removeFromTop (24);
        left = row.removeFromLeft (half);
        lblPitch = left.removeFromLeft (64);   pitchSlider.setBounds (left);
        r.removeFromTop (8);

        // Sections strip.
        auto secRow = r.removeFromTop (26);
        sectionCombo.setBounds (secRow.removeFromLeft (150));   secRow.removeFromLeft (4);
        addSectionBtn.setBounds (secRow.removeFromLeft (78));   secRow.removeFromLeft (4);
        delSectionBtn.setBounds (secRow.removeFromLeft (56));   secRow.removeFromLeft (6);
        splitBtn.setBounds (secRow.removeFromRight (106));      secRow.removeFromRight (4);
        secColourBtn.setBounds (secRow.removeFromRight (52));   secRow.removeFromRight (4);
        secNameEdit.setBounds (secRow.removeFromRight (120));   secRow.removeFromRight (4);
        sectionActionBox.setBounds (secRow);
        r.removeFromTop (4);

        auto secRow2 = r.removeFromTop (24);
        const int third = (secRow2.getWidth() - 16) / 3;
        auto s1 = secRow2.removeFromLeft (third); secRow2.removeFromLeft (8);
        auto s2 = secRow2.removeFromLeft (third); secRow2.removeFromLeft (8);
        auto s3 = secRow2;
        lblSecSpeed = s1.removeFromLeft (56); secSpeedSlider.setBounds (s1);
        lblSecPitch = s2.removeFromLeft (58); secPitchSlider.setBounds (s2);
        lblSecGain  = s3.removeFromLeft (56); secGainSlider.setBounds (s3);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        if (secNameEdit.hasKeyboardFocus (true))
            return false;
        const auto tr = player.getTrack (trackId);
        if (! tr) return false;
        const double t0 = MediaPlayer::effectiveTrimStart (*tr);
        const double t1 = MediaPlayer::effectiveTrimEnd (*tr);
        const double curPos = player.getActiveTrackId() == trackId
            ? player.getPositionSeconds() : scrubPreviewSec;

        if (key == juce::KeyPress::spaceKey)
        {
            playBtn.triggerClick();
            return true;
        }
        if (key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey)
        {
            const double delta = (key.getModifiers().isShiftDown() ? 1.0 : 0.05)
                               * (key == juce::KeyPress::rightKey ? 1.0 : -1.0);
            const double next = juce::jlimit (t0, t1, curPos + delta);
            scrubPreviewSec = next;
            if (player.getActiveTrackId() == trackId)
                player.seek (next);
            if (tr->hasVideo)
                video.seek (next);
            repaint (waveArea);
            return true;
        }
        const auto ch = juce::CharacterFunctions::toLowerCase (key.getTextCharacter());
        if (ch == 'i')
        {
            player.setTrackTrim (trackId, juce::jlimit (0.0, t1 - 0.1, curPos), tr->trimEndSec);
            notifyEdit();
            repaint (waveArea);
            return true;
        }
        if (ch == 'o')
        {
            player.setTrackTrim (trackId, tr->trimStartSec, juce::jlimit (t0 + 0.1, tr->durationSec, curPos));
            notifyEdit();
            repaint (waveArea);
            return true;
        }
        if ((key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
            && juce::isPositiveAndBelow (selectedSection, (int) tr->sections.size()))
        {
            delSectionBtn.triggerClick();
            return true;
        }
        return false;
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (! waveArea.contains (e.getPosition())) return;
        const auto tr = player.getTrack (trackId);
        if (! tr || tr->durationSec <= 0.0) return;

        if (e.mods.isShiftDown())
        {
            const double span = tr->durationSec / zoomFactor;
            viewOffsetSec = juce::jlimit (0.0, juce::jmax (0.0, tr->durationSec - span),
                                          viewOffsetSec - (double) w.deltaY * span * 0.25);
        }
        else
        {
            const double cursorFrac = juce::jlimit (0.0, 1.0, (double) (e.x - waveArea.getX()) / (double) juce::jmax (1, waveArea.getWidth()));
            const double oldSpan = tr->durationSec / zoomFactor;
            const double anchorSec = viewOffsetSec + cursorFrac * oldSpan;
            zoomFactor = juce::jlimit (1.0, 64.0, zoomFactor * (w.deltaY > 0 ? 1.25 : 0.8));
            const double newSpan = tr->durationSec / zoomFactor;
            viewOffsetSec = juce::jlimit (0.0, juce::jmax (0.0, tr->durationSec - newSpan), anchorSec - cursorFrac * newSpan);
        }
        repaint();
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! waveArea.contains (e.getPosition())) return;
        const auto tr = player.getTrack (trackId);
        if (! tr || tr->durationSec <= 0.0) return;
        const double dur = tr->durationSec;
        const double viewSpan = dur / zoomFactor;
        const double viewStart = juce::jlimit (0.0, juce::jmax (0.0, dur - viewSpan), viewOffsetSec);
        auto xFor = [&] (double sec) { return (float) waveArea.getX() + (float) ((sec - viewStart) / viewSpan) * (float) waveArea.getWidth(); };

        const double t0 = MediaPlayer::effectiveTrimStart (*tr);
        const double t1 = MediaPlayer::effectiveTrimEnd (*tr);

        if (e.y <= waveArea.getY() + 18)
        {
            for (int si = (int) tr->sections.size() - 1; si >= 0; --si)
            {
                const auto& sec = tr->sections[(size_t) si];
                if (sec.endSec <= sec.startSec) continue;
                const float sx0 = xFor (sec.startSec);
                const float sx1 = xFor (sec.endSec);
                if ((float) e.x >= sx0 && (float) e.x <= sx1)
                {
                    selectedSection = si;
                    rebuildSectionCombo();
                    const double jumpSec = juce::jlimit (t0, t1, sec.startSec);
                    scrubPreviewSec = jumpSec;
                    if (player.getActiveTrackId() == trackId)
                        player.seek (jumpSec);
                    if (tr->hasVideo)
                        video.seek (jumpSec);
                    repaint();
                    return;
                }
            }
        }

        dragTarget = DragNone;
        if (std::abs ((float) e.x - xFor (t0)) <= 10.0f) dragTarget = DragIn;
        else if (std::abs ((float) e.x - xFor (t1)) <= 10.0f) dragTarget = DragOut;
        else if (juce::isPositiveAndBelow (selectedSection, (int) tr->sections.size()))
        {
            const auto& sec = tr->sections[(size_t) selectedSection];
            if (std::abs ((float) e.x - xFor (sec.startSec)) <= 8.0f) dragTarget = DragSecStart;
            else if (std::abs ((float) e.x - xFor (sec.endSec)) <= 8.0f) dragTarget = DragSecEnd;
        }
        if (dragTarget == DragNone)
            dragTarget = DragScrub;
        mouseDrag (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragTarget == DragNone) return;
        const auto tr = player.getTrack (trackId);
        if (! tr || tr->durationSec <= 0.0) return;
        const double dur = tr->durationSec;
        const double viewSpan = dur / zoomFactor;
        const double viewStart = juce::jlimit (0.0, juce::jmax (0.0, dur - viewSpan), viewOffsetSec);
        double sec = juce::jlimit (0.0, dur, viewStart + ((double) (e.x - waveArea.getX()) / (double) juce::jmax (1, waveArea.getWidth())) * viewSpan);

        if (snapBtn.getToggleState() && tr->minPeaks.size() == MediaPlayer::kPeakBuckets && (dragTarget == DragIn || dragTarget == DragOut))
        {
            const int b0 = juce::jlimit (0, MediaPlayer::kPeakBuckets - 1, (int) (sec / dur * (double) MediaPlayer::kPeakBuckets));
            int bestB = b0;
            float bestAmp = 2.0f;
            for (int b = juce::jmax (0, b0 - 3); b <= juce::jmin (MediaPlayer::kPeakBuckets - 1, b0 + 3); ++b)
            {
                const float amp = juce::jmax (std::abs (tr->minPeaks[(size_t) b]), std::abs (tr->maxPeaks[(size_t) b]));
                if (amp < bestAmp) { bestAmp = amp; bestB = b; }
            }
            sec = ((double) bestB + 0.5) / (double) MediaPlayer::kPeakBuckets * dur;
        }

        const double t0 = MediaPlayer::effectiveTrimStart (*tr);
        const double t1 = MediaPlayer::effectiveTrimEnd (*tr);
        if (dragTarget == DragIn)
            player.setTrackTrim (trackId, juce::jmin (sec, t1 - 0.1), tr->trimEndSec);
        else if (dragTarget == DragOut)
            player.setTrackTrim (trackId, tr->trimStartSec, juce::jmax (sec, t0 + 0.1));
        else if (dragTarget == DragSecStart && juce::isPositiveAndBelow (selectedSection, (int) tr->sections.size()))
        {
            auto secs = tr->sections;
            secs[(size_t) selectedSection].startSec = juce::jmin (sec, secs[(size_t) selectedSection].endSec - 0.1);
            player.setTrackSections (trackId, secs);
        }
        else if (dragTarget == DragSecEnd && juce::isPositiveAndBelow (selectedSection, (int) tr->sections.size()))
        {
            auto secs = tr->sections;
            secs[(size_t) selectedSection].endSec = juce::jmax (sec, secs[(size_t) selectedSection].startSec + 0.1);
            player.setTrackSections (trackId, secs);
        }
        else if (dragTarget == DragScrub)
        {
            scrubPreviewSec = sec;
            if (player.getActiveTrackId() == trackId)
                player.seek (sec);
        }

        if (tr->hasVideo)
            video.seek (sec);
        repaint();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragTarget == DragIn || dragTarget == DragOut || dragTarget == DragSecStart || dragTarget == DragSecEnd)
            notifyEdit();
        dragTarget = DragNone;
    }

private:
    enum DragMode { DragNone = 0, DragIn, DragOut, DragSecStart, DragSecEnd, DragScrub };

    void timerCallback() override
    {
        if (player.getActiveTrackId() == trackId && player.isPlaying())
        {
            const double pos = juce::jmax (0.0, player.getPositionSeconds() - engine.getOutputLatencySeconds());
            if (video.hasVideo() && dragTarget == DragNone)
                video.setTime (pos);
            playBtn.setButtonText ("Pause");
            playBtn.setToggleState (true, juce::dontSendNotification);
            repaint (waveArea);
            repaint (videoArea);
        }
        else
        {
            playBtn.setButtonText ("Play");
            playBtn.setToggleState (false, juce::dontSendNotification);
            const auto seq = video.getFrameSequence();
            if (seq != lastVideoSeq)
            {
                lastVideoSeq = seq;
                repaint (videoArea);
            }
        }
    }

    void syncSpeedPitch()
    {
        player.setTrackSpeedPitch (trackId, (float) speedSlider.getValue(),
                                   (float) pitchSlider.getValue(), varispeedBtn.getToggleState());
        notifyEdit();
    }

    void syncFades()
    {
        player.setTrackFades (trackId, (float) fadeInSlider.getValue(), (float) fadeOutSlider.getValue(),
                              fadeCurveBox.getSelectedId() - 1);
        notifyEdit();
        repaint (waveArea);
    }

    void rebuildSectionCombo()
    {
        sectionCombo.clear (juce::dontSendNotification);
        if (auto tr = player.getTrack (trackId))
        {
            for (int i = 0; i < (int) tr->sections.size(); ++i)
                sectionCombo.addItem (tr->sections[(size_t) i].name, i + 1);
            if (! tr->sections.empty())
            {
                selectedSection = juce::jlimit (0, (int) tr->sections.size() - 1, selectedSection);
                sectionCombo.setSelectedId (selectedSection + 1, juce::dontSendNotification);
            }
        }
        syncSectionControls();
    }

    void syncSectionControls()
    {
        const auto tr = player.getTrack (trackId);
        const bool has = tr && juce::isPositiveAndBelow (selectedSection, (int) tr->sections.size());
        delSectionBtn.setEnabled (has);
        sectionActionBox.setEnabled (has);
        secNameEdit.setEnabled (has);
        secColourBtn.setEnabled (has);
        secSpeedSlider.setEnabled (has);
        secPitchSlider.setEnabled (has);
        secGainSlider.setEnabled (has);
        splitBtn.setEnabled (tr && ! tr->sections.empty());
        if (has)
        {
            const auto& sec = tr->sections[(size_t) selectedSection];
            secNameEdit.setText (sec.name, juce::dontSendNotification);
            secColourBtn.setColour (juce::TextButton::buttonColourId, juce::Colour (sec.colourArgb).withAlpha (0.85f));
            sectionActionBox.setSelectedId (sec.action + 1, juce::dontSendNotification);
            secSpeedSlider.setValue (sec.speed, juce::dontSendNotification);
            secPitchSlider.setValue (sec.pitchSemitones, juce::dontSendNotification);
            secGainSlider.setValue (sec.gainDb, juce::dontSendNotification);
        }
        else
        {
            secNameEdit.clear();
        }
    }

    void notifyEdit() { if (onModified) onModified(); }

    MixerEngine& engine;
    MediaPlayer& player;
    juce::String trackId;
    std::function<void()> onModified, onSoundboardChanged;
    VideoFrames video;
    juce::uint64 lastVideoSeq = 0;

    double zoomFactor = 1.0, viewOffsetSec = 0.0, scrubPreviewSec = 0.0;
    DragMode dragTarget = DragNone;
    int selectedSection = -1;

    juce::Rectangle<int> videoArea, waveArea, waveInfoArea;
    juce::Rectangle<int> lblGain, lblSpeed, lblPitch, lblFadeIn, lblFadeOut, lblSecSpeed, lblSecPitch, lblSecGain;

    juce::TextButton playBtn { "Play" }, snapBtn { "Snap 0" }, varispeedBtn { "Varispeed" },
                     normBtn { "Normalize" }, abSetABtn { "Set A" }, abSetBBtn { "Set B" },
                     abClearBtn { "Clr A-B" }, sendPadBtn { "To Soundboard..." },
                     exportBtn { "Export..." },
                     splitBtn { "Split Sections" }, resetBtn { "Reset" },
                     addSectionBtn { "+ Section" }, delSectionBtn { "Delete" }, secColourBtn { "Colour" };
    std::unique_ptr<juce::FileChooser> exportChooser;
    juce::TextEditor secNameEdit;
    DbSlider gainSlider, speedSlider, pitchSlider, fadeInSlider, fadeOutSlider, secSpeedSlider, secPitchSlider, secGainSlider;
    juce::ComboBox fadeCurveBox, sectionCombo, sectionActionBox;
};

class MediaPlayerPanel::EditorWindow : public juce::DocumentWindow
{
public:
    EditorWindow (MixerEngine& eng, MediaPlayer& mp, const juce::String& trackId,
                  std::function<void()> onEdit, std::function<void()> onSbChanged, std::function<void()> onCloseCb)
        : juce::DocumentWindow ("Media Editor - Trim, Video & Sections", Theme::p().window,
                                juce::DocumentWindow::closeButton | juce::DocumentWindow::maximiseButton),
          onClose (std::move (onCloseCb))
    {
        setUsingNativeTitleBar (false);
        setTitleBarHeight (26);
        setTitleBarTextCentred (false);
        auto* c = new EditorContent (eng, mp, trackId, std::move (onEdit), std::move (onSbChanged));
        setContentOwned (c, true);
        setResizable (true, false);
        setResizeLimits (680, 460, 1800, 1200);
        centreWithSize (860, 660);
        setVisible (true);
    }

    void lookAndFeelChanged() override
    {
        juce::DocumentWindow::lookAndFeelChanged();
        setBackgroundColour (Theme::p().window);
    }

    void closeButtonPressed() override { if (onClose) onClose(); }

private:
    std::function<void()> onClose;
};

//==============================================================================
// Detachable Cinema Pop-Out Window for full-size video watching + playlist control.
class MediaPlayerPanel::CinemaContent : public juce::Component, private juce::Timer
{
public:
    explicit CinemaContent (MixerEngine& eng, MediaPlayer& mp, std::function<void (const juce::String&)> onEdit)
        : engine (eng), player (mp), openEditor (std::move (onEdit))
    {
        wave = std::make_unique<MiniWaveform> (player);
        addAndMakeVisible (*wave);
        addAndMakeVisible (prevBtn);
        addAndMakeVisible (playBtn);
        addAndMakeVisible (nextBtn);
        addAndMakeVisible (qualBtn);
        addAndMakeVisible (editBtn);
        addAndMakeVisible (fsBtn);
        makeClickable (prevBtn);
        makeClickable (playBtn);
        makeClickable (nextBtn);
        makeClickable (qualBtn);
        makeClickable (editBtn);
        makeClickable (fsBtn);
        makeLamp (playBtn, "key");
        playBtn.setClickingTogglesState (false);
        qualBtn.setTooltip ("Choose video preview decoding quality.");

        setGlyph (prevBtn, "prev", "Previous track");
        setGlyph (nextBtn, "next", "Next track");
        prevBtn.onClick = [this] { player.previous(); };
        playBtn.onClick = [this] { player.togglePlayPause(); };
        nextBtn.onClick = [this] { player.next (true); };
        qualBtn.onClick = [this]
        {
            juce::PopupMenu m;
            const int curQ = player.previewQuality.load (std::memory_order_relaxed);
            m.addSectionHeader ("Preview Quality");
            m.addItem (1, "Auto (Sharp Fit)", true, curQ == MediaPlayer::PreviewAuto);
            m.addItem (2, "360p (Low CPU)", true, curQ == MediaPlayer::PreviewLow360);
            m.addItem (3, "480p (Balanced)", true, curQ == MediaPlayer::PreviewMed480);
            m.addItem (4, "720p (HD)", true, curQ == MediaPlayer::PreviewHigh720);
            m.addItem (5, "Full (Native)", true, curQ == MediaPlayer::PreviewFull);
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (qualBtn),
                [safe = juce::Component::SafePointer<CinemaContent> (this)] (int id)
                {
                    if (! safe || id <= 0) return;
                    safe->player.previewQuality.store (id - 1, std::memory_order_relaxed);
                    safe->qualBtn.setButtonText (previewQualityTag (id - 1));
                });
        };
        editBtn.onClick = [this] { if (openEditor) openEditor (player.getActiveTrackId()); };
        fsBtn.onClick = [this]
        {
            if (auto* w = findParentComponentOfClass<juce::DocumentWindow>())
                w->setFullScreen (! w->isFullScreen());
        };
        startTimerHz (30);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::p();
        g.fillAll (t.window);
        const auto tr = player.getActiveTrack();
        const auto vidFrame = player.getVideoFrames().getFrame();
        drawStagePicture (g, stageArea, vidFrame, tr ? &(*tr) : nullptr, player, false);

        g.setColour (t.text);
        g.setFont (Theme::ui (13.0f, true));
        g.drawText (tr ? (tr->artist.isNotEmpty() ? (tr->artist + " - " + tr->title) : tr->title) : "No media loaded",
                    titleArea, juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10);
        auto controls = r.removeFromBottom (30);
        prevBtn.setBounds (controls.removeFromLeft (42)); controls.removeFromLeft (4);
        playBtn.setBounds (controls.removeFromLeft (72)); controls.removeFromLeft (4);
        nextBtn.setBounds (controls.removeFromLeft (42)); controls.removeFromLeft (10);
        fsBtn.setBounds (controls.removeFromRight (82));  controls.removeFromRight (4);
        editBtn.setBounds (controls.removeFromRight (84)); controls.removeFromRight (4);
        qualBtn.setBounds (controls.removeFromRight (48)); controls.removeFromRight (8);
        titleArea = controls;

        r.removeFromBottom (6);
        wave->setBounds (r.removeFromBottom (36));
        r.removeFromBottom (8);
        stageArea = r;
    }

private:
    void timerCallback() override
    {
        player.syncVideoToPlayback (isShowing(), juce::jmax (480, stageArea.getWidth()), true, engine.getOutputLatencySeconds());
        qualBtn.setButtonText (previewQualityTag (player.previewQuality.load (std::memory_order_relaxed)));
        playBtn.setButtonText (player.isPlaying() ? "Pause" : "Play");
        playBtn.setToggleState (player.isPlaying(), juce::dontSendNotification);
        repaint (stageArea);
        repaint (titleArea);
        wave->repaint();
    }

    MixerEngine& engine;
    MediaPlayer& player;
    std::function<void (const juce::String&)> openEditor;
    std::unique_ptr<MiniWaveform> wave;
    juce::TextButton prevBtn { "<|" }, playBtn { "Play" }, nextBtn { "|>" },
                     qualBtn { "Auto" }, editBtn { "Trim / Edit" }, fsBtn { "Fullscreen" };
    juce::Rectangle<int> stageArea, titleArea;
};

class MediaPlayerPanel::CinemaWindow : public juce::DocumentWindow
{
public:
    CinemaWindow (MixerEngine& eng, MediaPlayer& mp, std::function<void (const juce::String&)> onEdit, std::function<void()> onCloseCb)
        : juce::DocumentWindow ("OpenMix Cinema - Media Player", Theme::p().window,
                                juce::DocumentWindow::allButtons),
          onClose (std::move (onCloseCb))
    {
        setUsingNativeTitleBar (false);
        setTitleBarHeight (26);
        setTitleBarTextCentred (false);
        setContentOwned (new CinemaContent (eng, mp, std::move (onEdit)), true);
        setResizable (true, false);
        setResizeLimits (240, 170, 3840, 2160);
        centreWithSize (824, 578);
        setVisible (true);
    }

    void lookAndFeelChanged() override
    {
        juce::DocumentWindow::lookAndFeelChanged();
        setBackgroundColour (Theme::p().window);
    }

    void closeButtonPressed() override { if (onClose) onClose(); }

private:
    std::function<void()> onClose;
};

//==============================================================================
MediaPlayerPanel::MediaPlayerPanel (MixerEngine& e)
    : engine (e),
      player (e.getMediaPlayer()),
      meter (e.getMediaPlayer().peakL, e.getMediaPlayer().peakR,
             e.getMediaPlayer().rmsL,  e.getMediaPlayer().rmsR)
{
    setWantsKeyboardFocus (true);
    miniWave = std::make_unique<MiniWaveform> (player);
    miniWave->onInteraction = [this] { if (onChanged) onChanged(); };
    addAndMakeVisible (*miniWave);

    for (auto* b : std::initializer_list<juce::TextButton*> {
            &previewQualityBtn, &popOutButton, &collapseStageButton, &shuffleButton, &prevButton, &playPauseButton,
            &nextButton, &repeatButton, &editTrackButton, &likeButton, &dmcaButton, &lufsButton,
            &xfadeButton, &duckAmountBtn, &addFilesBtn, &addUrlBtn, &playlistMenuBtn, &tracksTabBtn, &queueTabBtn, &clearQueueBtn })
    {
        makeClickable (*b);
        addAndMakeVisible (b);
    }

    for (int c = 0; c < 4; ++c)
    {
        auto& cb = cueButtons[(size_t) c];
        cb.setButtonText ("C" + juce::String (c + 1));
        cb.setTooltip ("Hot Cue " + juce::String (c + 1) + ": click to set or jump; right-click to clear.");
        makeClickable (cb);
        makeLamp (cb, "key");
        cb.setClickingTogglesState (false);
        cb.addMouseListener (this, false);
        cb.onClick = [this, c]
        {
            if (cueRightClickSuppress[(size_t) c] || juce::ModifierKeys::currentModifiers.isPopupMenu())
            {
                cueRightClickSuppress[(size_t) c] = false;
                return;
            }
            player.triggerHotCue (c);
            if (onChanged) onChanged();
            refresh();
        };
        addAndMakeVisible (cb);
    }

    makeLamp (playPauseButton, "key");
    playPauseButton.setClickingTogglesState (false);
    makeLamp (shuffleButton, "key");
    shuffleButton.setClickingTogglesState (false);
    setGlyph (shuffleButton, "shuffle", "Shuffle");
    setGlyph (prevButton, "prev", "Previous track");
    setGlyph (nextButton, "next", "Next track");
    makeLamp (repeatButton, "key");
    repeatButton.setClickingTogglesState (false);
    makeLamp (dmcaButton, "mute");
    makeLamp (lufsButton, "key");
    makeLamp (tracksTabBtn, "key");
    makeLamp (queueTabBtn, "key");
    makeLamp (likeButton, "key");
    likeButton.setClickingTogglesState (false);
    likeButton.setTooltip ("Mark or unmark the active track as a Favorite.");

    previewQualityBtn.setTooltip ("Adjust preview resolution/quality and small preview window size.");
    popOutButton.setTooltip ("Open pop-out Cinema video player window.");
    collapseStageButton.setTooltip ("Show or hide the video/visualizer preview.");
    previewQualityBtn.onClick = [this] { showPreviewOptionsMenu(); };
    dmcaButton.setTooltip ("DMCA Safe keeps media on hardware outputs and out of bus feeds and bus recordings. The separate Mix file still includes media.");
    lufsButton.setTooltip ("Auto-LUFS: automatically match perceived loudness across tracks.");
    xfadeButton.setTooltip ("Cycle equal-power crossfade duration between tracks (Off / 2s / 3s / 5s).");
    editTrackButton.setTooltip ("Open Trim, Video Scrub, Fades, Pitch/Speed & Sections Editor.");

    popOutButton.onClick = [this] { openCinemaWindow(); };
    collapseStageButton.onClick = [this]
    {
        stageCollapsed = ! stageCollapsed;
        collapseStageButton.setButtonText (stageCollapsed ? "Show" : "Hide");
        resized();
        repaint();
    };

    playPauseButton.onClick = [this] { player.togglePlayPause(); refresh(); };
    prevButton.onClick      = [this] { player.previous(); refresh(); };
    nextButton.onClick      = [this] { player.next (true); refresh(); };
    shuffleButton.onClick   = [this] { player.setShuffle (! player.isShuffle()); if (onChanged) onChanged(); refresh(); };
    repeatButton.onClick    = [this] { player.setRepeatMode ((player.getRepeatMode() + 1) % 3); if (onChanged) onChanged(); refresh(); };
    editTrackButton.onClick = [this] { openTrimEditor(); };
    likeButton.onClick      = [this]
    {
        if (const auto tr = player.getActiveTrack())
        {
            player.setTrackLiked (tr->id, ! tr->liked);
            if (onChanged) onChanged();
            refresh();
        }
    };
    dmcaButton.onClick = [this]
    {
        player.dmcaSafe.store (! player.dmcaSafe.load());
        if (onChanged) onChanged();
        refresh();
    };
    lufsButton.onClick = [this]
    {
        player.autoLufs.store (! player.autoLufs.load());
        if (onChanged) onChanged();
        refresh();
    };
    xfadeButton.onClick = [this]
    {
        const float cur = player.crossfadeSec.load();
        const float next = cur < 0.5f ? 2.0f : cur < 2.5f ? 3.0f : cur < 4.5f ? 5.0f : 0.0f;
        player.crossfadeSec.store (next);
        if (onChanged) onChanged();
        refresh();
    };

    volume.setRange (-60.0, 12.0, 0.1);
    volume.setTextValueSuffix (" dB");
    volume.setValue (player.volumeDb.load(), juce::dontSendNotification);
    volume.snapHome = true;
    volume.onValueChange = [this] { player.volumeDb.store ((float) volume.getValue()); };
    volume.onDragEnd     = [this] { if (onChanged) onChanged(); };
    addAndMakeVisible (volume);
    addAndMakeVisible (meter);

    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& btn = sendButtons[(size_t) b];
        makeLamp (btn, "key");
        btn.setClickingTogglesState (true);
        btn.onClick = [this, b]
        {
            player.busOn[b].store (sendButtons[(size_t) b].getToggleState());
            sendButtons[(size_t) b].repaint();
            if (onChanged) onChanged();
        };
        addChildComponent (btn);
    }

    duckCombo.onChange = [this]
    {
        const int id = duckCombo.getSelectedId();
        player.duckStrip.store (id <= 1 ? -1 : id - 2);
        if (onChanged) onChanged();
        refresh();
    };
    makeClickable (duckCombo);
    addAndMakeVisible (duckCombo);
    duckAmountBtn.setTooltip ("Cycle auto-duck attenuation depth (-6 / -12 / -18 / -24 dB).");
    duckAmountBtn.onClick = [this]
    {
        const float cur = player.duckDb.load();
        const float next = cur > -9.0f ? -12.0f : cur > -15.0f ? -18.0f : cur > -21.0f ? -24.0f : -6.0f;
        player.duckDb.store (next);
        if (onChanged) onChanged();
        refresh();
    };

    playlistCombo.onChange = [this]
    {
        const int id = playlistCombo.getSelectedId();
        if (id == 9001)
        {
            rebuildPlaylistMenu();
            promptNewPlaylist();
            return;
        }
        if (id == 1)      player.setActivePlaylist (MediaPlayer::kAllPlaylistId);
        else if (id == 2) player.setActivePlaylist (MediaPlayer::kFavoritesPlaylistId);
        else if (id == 3) player.setActivePlaylist (MediaPlayer::kVideosPlaylistId);
        else
        {
            const auto pls = player.getPlaylists();
            const int idx = id - 4;
            if (juce::isPositiveAndBelow (idx, (int) pls.size()))
                player.setActivePlaylist (pls[(size_t) idx].id);
        }
        refresh();
    };
    makeClickable (playlistCombo);
    addAndMakeVisible (playlistCombo);
    addFilesBtn.setTooltip ("Add audio or video files to the current playlist.");
    addFilesBtn.onClick = [this] { promptAddFiles(); };
    addUrlBtn.setTooltip ("Add HTTP/HTTPS stream or M3U8 radio URL.");
    addUrlBtn.onClick = [this] { promptAddUrl(); };
    playlistMenuBtn.setTooltip ("Playlist menu (new, rename, delete, import/export M3U8).");
    playlistMenuBtn.onClick = [this] { showPlaylistActionsMenu(); };

    searchEdit.setTextToShowWhenEmpty ("Search playlist...", Theme::p().textFaint);
    searchEdit.onTextChange = [this]
    {
        listModel->sync();
        trackListPtr->updateContent();
        repaint();
    };
    addAndMakeVisible (searchEdit);

    tracksTabBtn.onClick = [this] { viewingQueue = false; refresh(); };
    queueTabBtn.onClick  = [this] { viewingQueue = true;  refresh(); };
    clearQueueBtn.onClick = [this] { player.clearQueue(); if (onChanged) onChanged(); refresh(); };

    listModel = std::make_unique<TrackListModel> (*this);
    trackListPtr = std::make_unique<DraggableTrackList> (*this, *listModel);
    trackListPtr->setMultipleSelectionEnabled (true);
    trackListPtr->setRowHeight (38);
    trackListPtr->setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    trackListPtr->setOutlineThickness (0);
    if (auto* vp = trackListPtr->getViewport())
    {
        vp->setScrollBarsShown (false, false, true, false);
        vp->setScrollBarThickness (0);
    }
    addAndMakeVisible (*trackListPtr);

    lookAndFeelChanged();
    rebuildPlaylistMenu();
    rebuildDuckMenu();
    refresh();
    startTimerHz (30);
}

void MediaPlayerPanel::lookAndFeelChanged()
{
    const auto& t = Theme::p();
    searchEdit.setColour (juce::TextEditor::backgroundColourId, t.well);
    searchEdit.setColour (juce::TextEditor::textColourId, t.text);
    searchEdit.setColour (juce::TextEditor::outlineColourId, t.line);
    searchEdit.setColour (juce::TextEditor::focusedOutlineColourId, t.accent);
    searchEdit.applyColourToAllText (t.text);
    searchEdit.setTextToShowWhenEmpty ("Search playlist...", t.textFaint);
    repaint();
}

bool MediaPlayerPanel::keyPressed (const juce::KeyPress& key)
{
    if (searchEdit.hasKeyboardFocus (true))
        return false;
    if (key == juce::KeyPress::spaceKey)
    {
        player.togglePlayPause();
        refresh();
        return true;
    }
    if (key == juce::KeyPress ('a', juce::ModifierKeys::ctrlModifier, 0))
    {
        if (listModel->getNumRows() > 0)
            trackListPtr->selectRangeOfRows (0, listModel->getNumRows() - 1);
        return true;
    }
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        const auto sel = trackListPtr->getSelectedRows();
        if (sel.isEmpty())
            return false;
        std::vector<int> rows;
        for (int i = 0; i < sel.getNumRanges(); ++i)
        {
            const auto range = sel.getRange (i);
            for (int r = range.getStart(); r < range.getEnd(); ++r)
                if (juce::isPositiveAndBelow (r, (int) listModel->items.size()))
                    rows.push_back (r);
        }
        if (rows.empty())
            return false;
        std::sort (rows.rbegin(), rows.rend());
        const auto pl = player.getActivePlaylistId();
        const bool isCustomPl = pl != MediaPlayer::kAllPlaylistId && pl != MediaPlayer::kFavoritesPlaylistId && pl != MediaPlayer::kVideosPlaylistId;
        const int qSize = (int) player.getManualQueue().size();
        std::vector<juce::String> libraryIds;
        for (int r : rows)
        {
            const auto id = listModel->items[(size_t) r].id;
            if (viewingQueue)
            {
                if (r < qSize)   // rows past the queue are upcoming playlist tracks, not queue entries
                    player.removeQueueItem (r);
            }
            else if (key.getModifiers().isShiftDown() || ! isCustomPl)
                libraryIds.push_back (id);
            else
                player.removeTrackFromPlaylist (playlistIndexForRow (r), pl);
        }
        if (! libraryIds.empty())
        {
            // Library deletes have no undo and Backspace is easy to hit: ask first.
            auto* aw = new juce::AlertWindow ("Delete from library",
                                              libraryIds.size() == 1 ? juce::String ("Remove this track from the Media Player library?")
                                                                     : "Remove " + juce::String ((int) libraryIds.size()) + " tracks from the Media Player library?",
                                              juce::MessageBoxIconType::WarningIcon);
            aw->addButton ("Delete", 1, juce::KeyPress (juce::KeyPress::returnKey));
            aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
            aw->enterModalState (true, juce::ModalCallbackFunction::create ([this, aw, libraryIds] (int res)
            {
                if (res == 1)
                {
                    for (const auto& id : libraryIds)
                        player.removeTrack (id);
                    if (onChanged) onChanged();
                    refresh();
                }
                delete aw;
            }));
        }
        if (onChanged) onChanged();
        refresh();
        return true;
    }
    return false;
}

MediaPlayerPanel::~MediaPlayerPanel()
{
    editorWindow.reset();
    cinemaWindow.reset();
}

void MediaPlayerPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto tr = player.getActiveTrack();

    if (! stageCollapsed && ! stageBounds.isEmpty())
    {
        const auto vidFrame = (tr && tr->hasVideo) ? player.getVideoFrames().getFrame() : juce::Image();
        drawStagePicture (g, stageBounds, vidFrame, tr ? &(*tr) : nullptr, player, stageHovered);
        if (stageHovered || stageResizeHovered || draggingStageResize)
        {
            g.setColour (stageResizeHovered || draggingStageResize ? t.accent : t.textFaint.withAlpha (0.7f));
            g.fillRoundedRectangle ((float) stageBounds.getCentreX() - 18.0f,
                                    (float) stageBounds.getBottom() - 2.0f, 36.0f, 3.0f, 1.5f);
        }
    }

    // Track title & live metadata row.
    if (! titleArea.isEmpty())
    {
        g.setColour (t.text);
        g.setFont (Theme::ui (12.5f, true));
        const juce::String name = tr ? tr->title : "Media Player";
        g.drawText (name, titleArea, juce::Justification::centredLeft, true);
    }
    if (! metaArea.isEmpty())
    {
        g.setColour (t.textDim);
        g.setFont (Theme::mono (10.0f));
        if (tr)
        {
            const bool isLive = tr->isStreamUrl && tr->durationSec <= 0.0;
            const juce::String rightTime = isLive
                ? (formatSec (player.getPositionSeconds()) + " / LIVE")
                : (formatSec (MediaPlayer::elapsedSeconds (*tr, player.getPositionSeconds())) + " / " + formatSec (MediaPlayer::effectiveDuration (*tr)));
            const juce::String bpmTag = tr->bpm > 0.0 ? ("  " + juce::String (juce::roundToInt (tr->bpm)) + " BPM") : juce::String();
            const bool loading = tr->isStreamUrl && player.isResolvingActiveTrack();
            const juce::String leftSub = loading
                ? juce::String ("Loading stream media...")
                : ((tr->artist.isNotEmpty() ? tr->artist : tr->file.getFileExtension().toUpperCase().trimCharactersAtStart ("."))
                   + bpmTag
                   + (tr->hasVideo ? ("  " + juce::String (tr->videoHeight) + "p") : juce::String()));
            g.drawText (rightTime, metaArea, juce::Justification::centredRight);
            g.drawText (leftSub, metaArea.withTrimmedRight (96), juce::Justification::centredLeft, true);
        }
        else
        {
            const int n = (int) player.getTracksForPlaylist (player.getActivePlaylistId()).size();
            g.drawText (n == 0 ? "Empty playlist" : (juce::String (n) + (n == 1 ? " track ready" : " tracks ready")),
                        metaArea, juce::Justification::centredLeft);
        }
    }

    Theme::drawLegend (g, "Hot cues", cuesLegend);
    if (mixDividerY > 0)
    {
        g.setColour (t.line.withAlpha (0.65f));
        g.drawHorizontalLine (mixDividerY, 0.0f, (float) getWidth());
    }
    Theme::drawLegend (g, "Play on", sendsLegend);
    Theme::drawLegend (g, "Duck under", duckLegend);
    if (libDividerY > 0)
    {
        g.setColour (t.line.withAlpha (0.65f));
        g.drawHorizontalLine (libDividerY, 0.0f, (float) getWidth());
    }

    g.setColour (t.well);
    g.fillRoundedRectangle (listFrame.toFloat(), 5.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (listFrame.toFloat().reduced (0.5f), 5.0f, 1.0f);

    if (listModel->getNumRows() == 0 && ! listFrame.isEmpty())
    {
        g.setColour (t.textFaint);
        g.setFont (Theme::ui (11.5f));
        const auto curPl = player.getActivePlaylistId();
        const bool isCustomPl = curPl != MediaPlayer::kAllPlaylistId
                             && curPl != MediaPlayer::kFavoritesPlaylistId
                             && curPl != MediaPlayer::kVideosPlaylistId;
        const bool hasSearch = searchEdit.getText().trim().isNotEmpty();
        const juce::String emptyTxt = viewingQueue
            ? "Queue is empty"
            : hasSearch
                ? ("No tracks match \"" + searchEdit.getText().trim() + "\".")
                : isCustomPl
                    ? "Playlist is empty. Click + Add or + URL above, or right-click tracks in All Media."
                    : "No tracks yet. Click + Add, + URL, or drop audio/video files here.";
        g.drawFittedText (emptyTxt, listFrame.reduced (14), juce::Justification::centred, 3);
    }
}

void MediaPlayerPanel::resized()
{
    auto r = getLocalBounds();
    const int w = r.getWidth();
    const bool hasActive = player.getActiveTrack().has_value();

    // Stage bar (compact dropzone when empty or user-dragged height; expands cleanly to 16:9 when playing).
    if (! stageCollapsed)
    {
        const int maxForLayout = juce::jmax (110, r.getHeight() - 320);
        const int customH = player.previewHeightPx.load (std::memory_order_relaxed);
        const int targetH = customH > 0 ? customH : (hasActive ? juce::jmin (220, (w * 9) / 16) : 104);
        const int stageH = juce::jlimit (72, maxForLayout, targetH);
        stageBounds = r.removeFromTop (stageH);
        previewQualityBtn.setVisible (true);
        auto topRight = stageBounds.reduced (6).removeFromTop (22);
        collapseStageButton.setBounds (topRight.removeFromRight (44));
        topRight.removeFromRight (4);
        popOutButton.setBounds (topRight.removeFromRight (58));
        topRight.removeFromRight (4);
        previewQualityBtn.setBounds (topRight.removeFromRight (46));
        r.removeFromTop (5);
    }
    else
    {
        stageBounds = {};
        previewQualityBtn.setVisible (true);
        auto hdr = r.removeFromTop (22);
        collapseStageButton.setBounds (hdr.removeFromRight (44));
        hdr.removeFromRight (4);
        popOutButton.setBounds (hdr.removeFromRight (58));
        hdr.removeFromRight (4);
        previewQualityBtn.setBounds (hdr.removeFromRight (46));
        hdr.removeFromRight (6);
        titleArea = hdr;
        r.removeFromTop (2);
    }

    {
        auto titleRow = r.removeFromTop (20);
        if (editTrackButton.isVisible())
        {
            editTrackButton.setBounds (titleRow.removeFromRight (42));
            titleRow.removeFromRight (3);
        }
        likeButton.setBounds (titleRow.removeFromRight (36));
        titleRow.removeFromRight (4);
        if (! stageCollapsed)
            titleArea = titleRow;
    }

    metaArea = r.removeFromTop (16);
    r.removeFromTop (4);
    miniWave->setBounds (r.removeFromTop (26));
    r.removeFromTop (6);

    // Balanced Transport row: Shuffle on left, centered [Prev | Play | Next], Repeat on right.
    {
        auto trRow = r.removeFromTop (28);
        const int shufW = 36, repW = 36, stepW = 32;
        showRepeatMode (repeatButton, player.getRepeatMode());
        shuffleButton.setBounds (trRow.removeFromLeft (shufW));
        repeatButton.setBounds (trRow.removeFromRight (repW));
        auto mid = trRow.reduced (6, 0);
        const int playW = juce::jlimit (64, 110, mid.getWidth() - stepW * 2 - 8);
        const int clusterW = stepW * 2 + playW + 8;
        auto cluster = mid.withSizeKeepingCentre (clusterW, mid.getHeight());
        prevButton.setBounds (cluster.removeFromLeft (stepW));      cluster.removeFromLeft (4);
        playPauseButton.setBounds (cluster.removeFromLeft (playW)); cluster.removeFromLeft (4);
        nextButton.setBounds (cluster);
    }
    r.removeFromTop (5);

    // Hot Cues row with explicit legend so C1..C4 are immediately clear.
    {
        auto cueRow = r.removeFromTop (20);
        cuesLegend = cueRow.removeFromLeft (60);
        cueRow.removeFromLeft (4);
        const int cw = (cueRow.getWidth() - 9) / 4;
        for (int c = 0; c < 4; ++c)
        {
            cueButtons[(size_t) c].setBounds (cueRow.removeFromLeft (cw));
            cueRow.removeFromLeft (3);
        }
    }
    r.removeFromTop (6);
    mixDividerY = r.getY();
    r.removeFromTop (6);

    // Mix & Routing group: Volume + Meter, DMCA / LUFS / Xfade chips, Duck, Play On buses.
    {
        auto volRow = r.removeFromTop (24);
        meter.setBounds (volRow.removeFromRight (14));
        volRow.removeFromRight (4);
        volume.setBounds (volRow);
        r.removeFromTop (5);

        auto fxRow = r.removeFromTop (22);
        const int chipW = (fxRow.getWidth() - 6) / 3;
        dmcaButton.setBounds (fxRow.removeFromLeft (chipW)); fxRow.removeFromLeft (3);
        lufsButton.setBounds (fxRow.removeFromLeft (chipW)); fxRow.removeFromLeft (3);
        xfadeButton.setBounds (fxRow);
    }
    r.removeFromTop (5);

    // Duck under Strip row.
    {
        auto dRow = r.removeFromTop (22);
        duckLegend = dRow.removeFromLeft (68);
        duckAmountBtn.setBounds (dRow.removeFromRight (52));
        dRow.removeFromRight (4);
        duckCombo.setBounds (dRow);
    }
    r.removeFromTop (5);

    // Bus sends grid.
    sendsLegend = r.removeFromTop (14);
    r.removeFromTop (2);
    {
        int visibleSends = 0;
        for (int b = 0; b < kNumBuses; ++b)
            if (engine.getBus (b).active.load()) ++visibleSends;
        visibleSends = juce::jmax (1, visibleSends);
        const int perRow = w >= 360 ? juce::jmin (4, visibleSends) : (visibleSends > 4 ? 4 : juce::jmin (2, visibleSends));
        const int rows = (visibleSends + perRow - 1) / perRow;
        const int kw = (w - (perRow - 1) * 3) / perRow;
        auto sArea = r.removeFromTop (rows * 23);
        int col = 0;
        auto cur = sArea.removeFromTop (20);
        for (int b : engine.getBusDisplayOrder())
        {
            auto& btn = sendButtons[(size_t) b];
            if (! btn.isVisible()) continue;
            if (col == perRow)
            {
                sArea.removeFromTop (3);
                cur = sArea.removeFromTop (20);
                col = 0;
            }
            btn.setBounds (cur.removeFromLeft (kw));
            cur.removeFromLeft (3);
            ++col;
        }
    }
    r.removeFromTop (5);
    libDividerY = r.getY();
    r.removeFromTop (6);

    // Playlist bar + search + Playlist/Queue tabs + TrackList.
    {
        auto plRow = r.removeFromTop (24);
        playlistMenuBtn.setBounds (plRow.removeFromRight (26));
        plRow.removeFromRight (3);
        addUrlBtn.setBounds (plRow.removeFromRight (44));
        plRow.removeFromRight (3);
        addFilesBtn.setBounds (plRow.removeFromRight (46));
        plRow.removeFromRight (4);
        playlistCombo.setBounds (plRow);
        r.removeFromTop (4);

        auto filterRow = r.removeFromTop (22);
        if (clearQueueBtn.isVisible())
        {
            clearQueueBtn.setBounds (filterRow.removeFromRight (42));
            filterRow.removeFromRight (3);
        }
        const int tabW = w >= 300 ? 58 : 48;
        queueTabBtn.setBounds (filterRow.removeFromRight (tabW));
        filterRow.removeFromRight (2);
        tracksTabBtn.setBounds (filterRow.removeFromRight (tabW));
        filterRow.removeFromRight (4);
        searchEdit.setBounds (filterRow);
        r.removeFromTop (4);
    }

    listFrame = r.withHeight (juce::jmax (120, r.getHeight()));
    trackListPtr->setBounds (listFrame.reduced (2));
}

void MediaPlayerPanel::timerCallback()
{
    if (! isShowing() && cinemaWindow == nullptr)
        return;

    meter.tick();
    const bool showVideo = (! stageCollapsed && isShowing()) || cinemaWindow != nullptr;
    player.syncVideoToPlayback (showVideo, isCinemaOpen() ? 1280 : juce::jmax (320, stageBounds.getWidth()),
                                false, engine.getOutputLatencySeconds());

    // Bursts of changes (library analysis, imports) refresh at most ~5x/s; a lone change refreshes at once.
    const auto chg = player.getChangeCounter();
    const auto nowMs = juce::Time::getMillisecondCounter();
    if (chg != seenChangeCounter && nowMs - lastRefreshMs >= 200)
    {
        seenChangeCounter = chg;
        refresh();
    }

    const auto seq = player.getVideoFrames().getFrameSequence();
    if (seq != seenVideoSeq || player.isPlaying())
    {
        seenVideoSeq = seq;
        if (! stageCollapsed) repaint (stageBounds);
        repaint (metaArea);
        miniWave->repaint();
    }
}

void MediaPlayerPanel::refresh()
{
    lastRefreshMs = juce::Time::getMillisecondCounter();
    const auto active = player.getActiveTrack();
    playPauseButton.setButtonText (player.isPlaying() ? "Pause" : "Play");
    playPauseButton.setToggleState (player.isPlaying(), juce::dontSendNotification);
    shuffleButton.setToggleState (player.isShuffle(), juce::dontSendNotification);
    showRepeatMode (repeatButton, player.getRepeatMode());

    likeButton.setEnabled (active.has_value());
    likeButton.setToggleState (active && active->liked, juce::dontSendNotification);
    const bool allowTrimEdit = active.has_value() && ! active->isStreamUrl;
    const bool wasTrimVis = editTrackButton.isVisible();
    editTrackButton.setVisible (allowTrimEdit);
    editTrackButton.setEnabled (allowTrimEdit);
    if (allowTrimEdit != wasTrimVis || active.has_value() != hadActiveTrackForLayout)
    {
        hadActiveTrackForLayout = active.has_value();
        resized();
    }
    for (int c = 0; c < 4; ++c)
    {
        const bool isLive = ! active.has_value() || (active->isStreamUrl && active->durationSec <= 0.0);
        const bool hasCue = active.has_value() && active->hotCues[(size_t) c] >= 0.0;
        cueButtons[(size_t) c].setEnabled (! isLive);
        cueButtons[(size_t) c].setToggleState (hasCue, juce::dontSendNotification);
    }

    const auto dmca = player.dmcaSafe.load();
    dmcaButton.setToggleState (dmca, juce::dontSendNotification);
    dmcaButton.setButtonText (dmca ? "DMCA ON" : "DMCA Safe");
    previewQualityBtn.setButtonText (previewQualityTag (player.previewQuality.load (std::memory_order_relaxed)));
    lufsButton.setToggleState (player.autoLufs.load(), juce::dontSendNotification);
    const float xf = player.crossfadeSec.load();
    xfadeButton.setButtonText (xf < 0.5f ? "Xfade Off" : ("Xfade " + juce::String (juce::roundToInt (xf)) + "s"));

    if (! volume.isMouseButtonDown())
        volume.setValue (player.volumeDb.load(), juce::dontSendNotification);

    for (int b = 0; b < kNumBuses; ++b)
    {
        const bool vis = engine.getBus (b).active.load();
        sendButtons[(size_t) b].setVisible (vis);
        sendButtons[(size_t) b].setButtonText (engine.getBusName (b));
        const bool blockedByDmca = dmca && engine.isVirtualBus (b);
        sendButtons[(size_t) b].setEnabled (! blockedByDmca);
        sendButtons[(size_t) b].setToggleState (player.busOn[b].load() && ! blockedByDmca, juce::dontSendNotification);
    }

    tracksTabBtn.setToggleState (! viewingQueue, juce::dontSendNotification);
    queueTabBtn.setToggleState (viewingQueue, juce::dontSendNotification);
    const auto qSize = (int) player.getManualQueue().size();
    queueTabBtn.setButtonText (qSize > 0 ? ("Queue (" + juce::String (qSize) + ")") : "Queue");
    clearQueueBtn.setVisible (viewingQueue && qSize > 0);

    rebuildPlaylistMenu();
    rebuildDuckMenu();
    listModel->sync();
    trackListPtr->updateContent();
    resized();
    repaint();
}

// List rows may be a search-filtered subset: map a row to its index in the active playlist's trackIds.
int MediaPlayerPanel::playlistIndexForRow (int row) const
{
    const auto& items = listModel->items;
    if (! juce::isPositiveAndBelow (row, (int) items.size()))
        return -1;
    const auto id = items[(size_t) row].id;
    int nth = 0;   // the same track can appear more than once in a playlist
    for (int i = 0; i < row; ++i)
        if (items[(size_t) i].id == id)
            ++nth;
    const auto activeId = player.getActivePlaylistId();
    for (const auto& pl : player.getPlaylists())
        if (pl.id == activeId)
            for (int i = 0; i < (int) pl.trackIds.size(); ++i)
                if (pl.trackIds[(size_t) i] == id && nth-- == 0)
                    return i;
    return -1;
}

void MediaPlayerPanel::rebuildPlaylistMenu()
{
    const auto counts = player.getPlaylistCounts();
    const auto pls = player.getPlaylists();
    juce::StringArray labels { "All Media (" + juce::String (counts.all) + ")",
                               "Favorites (" + juce::String (counts.favorites) + ")",
                               "Videos Only (" + juce::String (counts.videos) + ")" };
    for (const auto& pl : pls)
        labels.add (pl.name + " (" + juce::String ((int) pl.trackIds.size()) + ")");

    const auto activeId = player.getActivePlaylistId();
    int selId = 1;
    if (activeId == MediaPlayer::kFavoritesPlaylistId) selId = 2;
    else if (activeId == MediaPlayer::kVideosPlaylistId) selId = 3;
    else
        for (int i = 0; i < (int) pls.size(); ++i)
            if (pls[(size_t) i].id == activeId) { selId = 4 + i; break; }

    if (labels != playlistMenuSig || playlistCombo.getNumItems() == 0)
    {
        playlistMenuSig = labels;
        playlistCombo.clear (juce::dontSendNotification);
        for (int i = 0; i < labels.size(); ++i)
            playlistCombo.addItem (labels[i], 1 + i);
        playlistCombo.addSeparator();
        playlistCombo.addItem ("+ New Playlist...", 9001);
    }
    playlistCombo.setSelectedId (selId, juce::dontSendNotification);
}

void MediaPlayerPanel::rebuildDuckMenu()
{
    juce::StringArray sig;
    for (int s : engine.getStripDisplayOrder())
        if (engine.getStrip (s).active.load())
            sig.add (juce::String (s) + ":" + engine.getStripName (s));
    if (sig != duckMenuSig || duckCombo.getNumItems() == 0)
    {
        duckMenuSig = sig;
        duckCombo.clear (juce::dontSendNotification);
        duckCombo.addItem ("Off", 1);
        for (int s : engine.getStripDisplayOrder())
            if (engine.getStrip (s).active.load())
                duckCombo.addItem (engine.getStripName (s), 2 + s);
    }
    const int ds = player.duckStrip.load();
    duckCombo.setSelectedId (ds >= 0 && engine.getStrip (ds).active.load() ? (2 + ds) : 1, juce::dontSendNotification);
    duckAmountBtn.setButtonText (juce::String (juce::roundToInt (player.duckDb.load())) + " dB");
    duckAmountBtn.setEnabled (ds >= 0);
}

void MediaPlayerPanel::showPlaylistActionsMenu()
{
    juce::PopupMenu m;
    m.addItem ("Add media files...", [this] { promptAddFiles(); });
    m.addItem ("Add stream URL (HTTP/HLS)...", [this] { promptAddUrl(); });
    m.addItem ("Add folder (recursive)...", [this] { promptAddFolder(); });
    m.addSeparator();
    m.addItem ("New playlist...", [this] { promptNewPlaylist(); });
    const auto curPl = player.getActivePlaylistId();
    const bool isCustom = curPl != MediaPlayer::kAllPlaylistId
                       && curPl != MediaPlayer::kFavoritesPlaylistId
                       && curPl != MediaPlayer::kVideosPlaylistId;
    m.addItem ("Rename current playlist...", isCustom, false, [this, curPl]
    {
        auto* aw = new juce::AlertWindow ("Rename playlist", "New playlist name:", juce::MessageBoxIconType::NoIcon);
        aw->addTextEditor ("name", "");
        aw->addButton ("Rename", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([this, curPl, aw] (int res)
        {
            if (res == 1)
            {
                player.renamePlaylist (curPl, aw->getTextEditorContents ("name"));
                if (onChanged) onChanged();
            }
            delete aw;
        }));
    });
    m.addItem ("Duplicate current playlist", isCustom, false, [this, curPl]
    {
        const auto dup = player.duplicatePlaylist (curPl);
        if (dup.isNotEmpty())
        {
            player.setActivePlaylist (dup);
            if (onChanged) onChanged();
        }
    });
    m.addItem ("Delete current playlist (keep tracks)", isCustom, false, [this, curPl]
    {
        player.deletePlaylist (curPl, false);
        if (onChanged) onChanged();
    });
    m.addItem ("Delete current playlist & its tracks", isCustom, false, [this, curPl]
    {
        player.deletePlaylist (curPl, true);
        if (onChanged) onChanged();
    });
    const auto allPls = player.getPlaylists();
    if (! allPls.empty())
    {
        juce::PopupMenu delMenu;
        for (const auto& pl : allPls)
        {
            juce::PopupMenu perPl;
            perPl.addItem ("Remove playlist only", [this, pid = pl.id]
            {
                player.deletePlaylist (pid, false);
                if (onChanged) onChanged();
            });
            perPl.addItem ("Remove playlist & its tracks", [this, pid = pl.id]
            {
                player.deletePlaylist (pid, true);
                if (onChanged) onChanged();
            });
            delMenu.addSubMenu (pl.name, perPl);
        }
        m.addSubMenu ("Delete playlist", delMenu);
    }
    m.addItem ("Clear All Media...", ! player.getAllTracks().empty(), false, [this]
    {
        auto* aw = new juce::AlertWindow ("Clear All Media",
                                          "Remove every track and custom playlist from Media Player?",
                                          juce::MessageBoxIconType::WarningIcon);
        aw->addButton ("Clear All", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([this, aw] (int res)
        {
            if (res == 1)
            {
                player.clearLibrary();
                if (onChanged) onChanged();
            }
            delete aw;
        }));
    });
    m.addSeparator();
    m.addItem ("Import M3U playlist...", [this]
    {
        fileChooser = std::make_unique<juce::FileChooser> ("Import M3U / M3U8 Playlist", juce::File(), "*.m3u;*.m3u8");
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [this] (const juce::FileChooser& ch)
            {
                if (ch.getResult().existsAsFile() && player.importM3U (ch.getResult()))
                    if (onChanged) onChanged();
            });
    });
    m.addItem ("Export current playlist as M3U8...", [this, curPl]
    {
        fileChooser = std::make_unique<juce::FileChooser> ("Export M3U8 Playlist", juce::File(), "*.m3u8");
        fileChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
            [this, curPl] (const juce::FileChooser& ch)
            {
                if (ch.getResult() != juce::File())
                    player.exportM3U (ch.getResult(), curPl);
            });
    });
    const auto cacheBytes = StreamResolver::getStreamCacheBytes();
    if (cacheBytes > 0)
    {
        m.addSeparator();
        m.addItem ("Clear cached stream media (" + juce::File::descriptionOfSizeInBytes (cacheBytes) + ")", [this]
        {
            juce::StringArray keep;
            if (const auto active = player.getActiveTrack(); active && active->isStreamUrl)
                keep.add (active->streamUrl);
            StreamResolver::clearStreamCache (keep);
            if (onChanged) onChanged();
        });
    }
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (playlistMenuBtn));
}

void MediaPlayerPanel::showTrackContextMenu (const MediaPlayer::Track& tr, int row)
{
    if (trackListPtr != nullptr && ! trackListPtr->isRowSelected (row))
        trackListPtr->selectRow (row);

    std::vector<int> selectedRows;
    std::vector<juce::String> selectedIds;
    if (trackListPtr != nullptr)
    {
        const auto sel = trackListPtr->getSelectedRows();
        for (int i = 0; i < sel.getNumRanges(); ++i)
        {
            const auto range = sel.getRange (i);
            for (int r = range.getStart(); r < range.getEnd(); ++r)
            {
                if (juce::isPositiveAndBelow (r, (int) listModel->items.size()))
                {
                    selectedRows.push_back (r);
                    selectedIds.push_back (listModel->items[(size_t) r].id);
                }
            }
        }
    }
    if (selectedIds.empty())
    {
        selectedRows.push_back (row);
        selectedIds.push_back (tr.id);
    }

    if (selectedIds.size() > 1)
    {
        const int count = (int) selectedIds.size();
        juce::PopupMenu m;
        m.addSectionHeader (juce::String (count) + " tracks selected");
        m.addItem ("Add " + juce::String (count) + " tracks to Queue", [this, selectedIds]
        {
            for (const auto& id : selectedIds)
                player.enqueueTrack (id, false);
        });
        m.addItem ("Add " + juce::String (count) + " tracks to Favorites", [this, selectedIds]
        {
            for (const auto& id : selectedIds)
                player.setTrackLiked (id, true);
            if (onChanged) onChanged();
        });
        m.addSeparator();
        const auto pls = player.getPlaylists();
        {
            juce::PopupMenu plMenu;
            for (const auto& pl : pls)
            {
                plMenu.addItem (pl.name, [this, selectedIds, pid = pl.id]
                {
                    for (const auto& id : selectedIds)
                        player.addTrackToPlaylist (id, pid);
                    if (onChanged) onChanged();
                });
            }
            if (! pls.empty())
                plMenu.addSeparator();
            plMenu.addItem ("+ New playlist from selected...", [this, selectedIds]
            {
                auto* aw = new juce::AlertWindow ("New Playlist", "Playlist name:", juce::MessageBoxIconType::NoIcon);
                aw->addTextEditor ("name", "");
                aw->addButton ("Create & Add", 1, juce::KeyPress (juce::KeyPress::returnKey));
                aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
                aw->enterModalState (true, juce::ModalCallbackFunction::create ([this, selectedIds, aw] (int res)
                {
                    if (res == 1)
                    {
                        const auto pid = player.createPlaylist (aw->getTextEditorContents ("name"));
                        for (const auto& id : selectedIds)
                            player.addTrackToPlaylist (id, pid);
                        player.setActivePlaylist (pid);
                        if (onChanged) onChanged();
                        refresh();
                    }
                    delete aw;
                }));
            });
            m.addSubMenu ("Add " + juce::String (count) + " tracks to playlist", plMenu);
        }
        const auto curPl = player.getActivePlaylistId();
        if (! viewingQueue && curPl != MediaPlayer::kAllPlaylistId && curPl != MediaPlayer::kFavoritesPlaylistId && curPl != MediaPlayer::kVideosPlaylistId)
        {
            std::vector<int> plIndices;   // resolved now: rows may be a search-filtered subset
            for (int r : selectedRows)
                plIndices.push_back (playlistIndexForRow (r));
            m.addItem ("Remove " + juce::String (count) + " tracks from playlist", [this, plIndices, curPl]
            {
                auto sorted = plIndices;
                std::sort (sorted.rbegin(), sorted.rend());
                for (int idx : sorted)
                    player.removeTrackFromPlaylist (idx, curPl);
                if (onChanged) onChanged();
            });
        }
        m.addItem ("Delete " + juce::String (count) + " tracks from library", [this, selectedIds]
        {
            for (const auto& id : selectedIds)
                player.removeTrack (id);
            if (onChanged) onChanged();
        });
        m.showMenuAsync (juce::PopupMenu::Options().withMousePosition());
        return;
    }

    juce::PopupMenu m;
    m.addSectionHeader (tr.title);
    m.addItem ("Play now", [this, id = tr.id] { player.playTrack (id); if (onChanged) onChanged(); });
    m.addItem ("Play next in Queue", [this, id = tr.id] { player.enqueueTrack (id, true); });
    m.addItem ("Add to Queue", [this, id = tr.id] { player.enqueueTrack (id, false); });
    m.addItem (tr.liked ? "Remove from Favorites" : "Add to Favorites", [this, id = tr.id, liked = tr.liked]
    {
        player.setTrackLiked (id, ! liked);
        if (onChanged) onChanged();
    });
    m.addSeparator();
    if (! tr.isStreamUrl)
        m.addItem ("Edit Trim, Video, Pitch & Sections...", [this, id = tr.id] { openTrimEditor (id); });
    m.addItem ("Rename title / artist...", [this, tr]
    {
        auto* aw = new juce::AlertWindow ("Edit Track Metadata", "Title and Artist shown in playlist & remote:", juce::MessageBoxIconType::NoIcon);
        aw->addTextEditor ("title", tr.title, "Title:");
        aw->addTextEditor ("artist", tr.artist, "Artist:");
        aw->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
        aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        aw->enterModalState (true, juce::ModalCallbackFunction::create ([this, id = tr.id, aw] (int res)
        {
            if (res == 1)
            {
                const auto tName = aw->getTextEditorContents ("title").trim();
                const auto aName = aw->getTextEditorContents ("artist").trim();
                if (tName.isNotEmpty())
                {
                    player.setTrackMetadata (id, tName, aName);
                    if (onChanged) onChanged();
                }
            }
            delete aw;
        }));
    });
    if (! tr.isStreamUrl)
    {
        m.addItem ("Create trimmed clip copy", [this, tr]
        {
            player.duplicateVirtualTrack (tr.id, tr.title + " (Edit)", tr.trimStartSec, tr.trimEndSec);
            if (onChanged) onChanged();
        });
        {
            juce::PopupMenu sbMenu;
            auto& sb = engine.getSoundboard();
            for (int p = 0; p < Soundboard::numPads; ++p)
            {
                if (p > 0 && p % Soundboard::padsPerPage == 0)
                    sbMenu.addColumnBreak();
                const auto info = sb.getPadInfo (p);
                const char pgName = (char) ('A' + p / Soundboard::padsPerPage);
                const int slot = (p % Soundboard::padsPerPage + 1) % 10;
                const auto label = juce::String::charToString (pgName) + juce::String (slot)
                                 + (info.name.isNotEmpty() ? (" - " + info.name) : juce::String (" (empty)"));
                sbMenu.addItem (label, [this, tr, p]
                {
                    juce::String err;
                    if (player.sendSliceToSoundboard (tr.id, MediaPlayer::effectiveTrimStart (tr),
                                                      MediaPlayer::effectiveTrimEnd (tr),
                                                      engine.getSoundboard(), p, err))
                    {
                        if (onSoundboardModified) onSoundboardModified();
                    }
                });
            }
            m.addSubMenu ("Send to Soundboard pad", sbMenu);
        }
    }
    m.addSeparator();

    const auto pls = player.getPlaylists();
    {
        juce::PopupMenu plMenu;
        for (const auto& pl : pls)
        {
            const bool inPl = std::find (pl.trackIds.begin(), pl.trackIds.end(), tr.id) != pl.trackIds.end();
            plMenu.addItem (pl.name, ! inPl, inPl, [this, id = tr.id, pid = pl.id]
            {
                player.addTrackToPlaylist (id, pid);
                if (onChanged) onChanged();
            });
        }
        if (! pls.empty())
            plMenu.addSeparator();
        plMenu.addItem ("+ New playlist with this track...", [this, id = tr.id]
        {
            auto* aw = new juce::AlertWindow ("New Playlist", "Playlist name:", juce::MessageBoxIconType::NoIcon);
            aw->addTextEditor ("name", "");
            aw->addButton ("Create & Add", 1, juce::KeyPress (juce::KeyPress::returnKey));
            aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
            aw->enterModalState (true, juce::ModalCallbackFunction::create ([this, id, aw] (int res)
            {
                if (res == 1)
                {
                    const auto pid = player.createPlaylist (aw->getTextEditorContents ("name"));
                    player.addTrackToPlaylist (id, pid);
                    player.setActivePlaylist (pid);
                    if (onChanged) onChanged();
                    refresh();
                }
                delete aw;
            }));
        });
        m.addSubMenu ("Add to playlist", plMenu);
    }

    if (! tr.isStreamUrl && tr.missing)
    {
        m.addItem ("Locate missing file...", [this, id = tr.id]
        {
            fileChooser = std::make_unique<juce::FileChooser> ("Locate media file", juce::File(), "*.*");
            fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [this, id] (const juce::FileChooser& ch)
                {
                    if (ch.getResult().existsAsFile())
                    {
                        player.setTrackFile (id, ch.getResult());
                        if (onChanged) onChanged();
                    }
                });
        });
    }

    const auto curPl = player.getActivePlaylistId();
    if (! viewingQueue && curPl != MediaPlayer::kAllPlaylistId && curPl != MediaPlayer::kFavoritesPlaylistId && curPl != MediaPlayer::kVideosPlaylistId)
    {
        m.addItem ("Remove from playlist", [this, plIndex = playlistIndexForRow (row), curPl]
        {
            player.removeTrackFromPlaylist (plIndex, curPl);
            if (onChanged) onChanged();
        });
    }
    m.addItem ("Delete from library", [this, id = tr.id]
    {
        player.removeTrack (id);
        if (onChanged) onChanged();
    });

    m.showMenuAsync (juce::PopupMenu::Options().withMousePosition());
}

void MediaPlayerPanel::promptAddFiles()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Add Audio or Video Media", juce::File(),
        "*.wav;*.flac;*.mp3;*.ogg;*.aiff;*.m4a;*.aac;*.wma;*.mp4;*.m4v;*.mov;*.mkv;*.avi;*.wmv;*.webm");
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::canSelectMultipleItems,
        [this] (const juce::FileChooser& ch)
        {
            if (player.addFiles (ch.getResults()) > 0 && onChanged)
                onChanged();
        });
}

void MediaPlayerPanel::promptAddFolder()
{
    fileChooser = std::make_unique<juce::FileChooser> ("Add Folder of Audio & Video Media");
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [this] (const juce::FileChooser& ch)
        {
            if (ch.getResult().isDirectory() && player.addFolder (ch.getResult()) > 0 && onChanged)
                onChanged();
        });
}

void MediaPlayerPanel::promptAddUrl()
{
    auto* aw = new juce::AlertWindow ("Add Stream or Page URL",
                                      "Paste a link from YouTube (playlists/mixes create their own playlist), "
                                      "YouTube Music, SoundCloud, Bandcamp, Twitch, or .mp3/.m3u8:",
                                      juce::MessageBoxIconType::NoIcon);
    aw->addTextEditor ("url", "https://");
    aw->addTextEditor ("title", "");
    if (auto* ed = aw->getTextEditor ("title"))
        ed->setTextToShowWhenEmpty ("Optional custom title (auto-fetched for links)", Theme::p().textFaint);

    const auto pls = player.getPlaylists();
    const auto curPl = player.getActivePlaylistId();
    juce::StringArray plOpts;
    plOpts.add ("Current view / All Media");
    int curIdx = 0;
    for (int i = 0; i < (int) pls.size(); ++i)
    {
        plOpts.add (pls[(size_t) i].name);
        if (pls[(size_t) i].id == curPl)
            curIdx = 1 + i;
    }
    plOpts.add ("+ New Playlist...");
    aw->addComboBox ("playlist", plOpts, "Target playlist:");
    if (auto* cb = aw->getComboBoxComponent ("playlist"))
        cb->setSelectedItemIndex (curIdx, juce::dontSendNotification);

    aw->addButton ("Add Stream", 1, juce::KeyPress (juce::KeyPress::returnKey));
    aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    aw->enterModalState (true, juce::ModalCallbackFunction::create ([this, aw, pls] (int res)
    {
        if (res == 1)
        {
            const auto url = aw->getTextEditorContents ("url").trim();
            const auto title = aw->getTextEditorContents ("title").trim();
            juce::String targetPl;
            if (auto* cb = aw->getComboBoxComponent ("playlist"))
            {
                const int sel = cb->getSelectedItemIndex();
                if (sel >= 1 && sel <= (int) pls.size())
                    targetPl = pls[(size_t) (sel - 1)].id;
                else if (sel == (int) pls.size() + 1)
                {
                    targetPl = player.createPlaylist ({});
                    player.setActivePlaylist (targetPl);
                }
            }
            if (player.addUrl (url, title, targetPl).isNotEmpty())
            {
                if (onChanged) onChanged();
                refresh();
            }
        }
        delete aw;
    }));
}

void MediaPlayerPanel::promptNewPlaylist()
{
    auto* aw = new juce::AlertWindow ("New Playlist", "Playlist name:", juce::MessageBoxIconType::NoIcon);
    aw->addTextEditor ("name", "");
    aw->addButton ("Create", 1, juce::KeyPress (juce::KeyPress::returnKey));
    aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    if (auto* ed = aw->getTextEditor ("name"))
    {
        juce::Component::SafePointer<juce::TextEditor> safeEd (ed);
        juce::MessageManager::callAsync ([safeEd]
        {
            if (safeEd != nullptr)
                safeEd->grabKeyboardFocus();
        });
    }
    aw->enterModalState (true, juce::ModalCallbackFunction::create ([this, aw] (int res)
    {
        if (res == 1)
        {
            const auto pid = player.createPlaylist (aw->getTextEditorContents ("name"));
            player.setActivePlaylist (pid);
            if (onChanged) onChanged();
            refresh();
        }
        delete aw;
    }));
}

void MediaPlayerPanel::openCinemaWindow()
{
    if (cinemaWindow != nullptr)
    {
        cinemaWindow->toFront (true);
        return;
    }
    cinemaWindow = std::make_unique<CinemaWindow> (
        engine, player,
        [this] (const juce::String& tid) { openTrimEditor (tid); },
        [this] { juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MediaPlayerPanel> (this)] { if (safe) safe->cinemaWindow.reset(); }); });
}

void MediaPlayerPanel::openTrimEditor (const juce::String& trackId)
{
    const auto targetId = trackId.isNotEmpty() ? trackId : player.getActiveTrackId();
    if (targetId.isEmpty())
        return;
    editorWindow.reset();
    editorWindow = std::make_unique<EditorWindow> (
        engine, player, targetId,
        [this] { if (onChanged) onChanged(); refresh(); },
        [this] { if (onSoundboardModified) onSoundboardModified(); },
        [this] { juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MediaPlayerPanel> (this)] { if (safe) safe->editorWindow.reset(); }); });
}

bool MediaPlayerPanel::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& path : files)
    {
        const juce::File f (path);
        if (f.isDirectory() || MediaPlayer::isSupportedMediaFile (f))
            return true;
    }
    return false;
}

void MediaPlayerPanel::filesDropped (const juce::StringArray& files, int, int)
{
    juce::Array<juce::File> list;
    for (const auto& p : files)
        list.add (juce::File (p));
    if (player.addFiles (list) > 0 && onChanged)
        onChanged();
}

juce::Rectangle<int> MediaPlayerPanel::getStageResizeZone() const noexcept
{
    if (stageCollapsed || stageBounds.isEmpty())
        return {};
    return { stageBounds.getX(), stageBounds.getBottom() - 4, stageBounds.getWidth(), 9 };
}

void MediaPlayerPanel::showPreviewOptionsMenu()
{
    juce::PopupMenu m;
    const int curQ = player.previewQuality.load (std::memory_order_relaxed);
    const int curH = player.previewHeightPx.load (std::memory_order_relaxed);
    m.addSectionHeader ("Preview Quality");
    m.addItem (1, "Auto (Sharp Fit)", true, curQ == MediaPlayer::PreviewAuto);
    m.addItem (2, "360p (Low CPU / Data)", true, curQ == MediaPlayer::PreviewLow360);
    m.addItem (3, "480p (Balanced)", true, curQ == MediaPlayer::PreviewMed480);
    m.addItem (4, "720p (HD)", true, curQ == MediaPlayer::PreviewHigh720);
    m.addItem (5, "Full (Native Resolution)", true, curQ == MediaPlayer::PreviewFull);
    m.addSeparator();
    m.addSectionHeader ("Small Preview Window Size");
    m.addItem (10, "Auto Height (16:9 / Compact Empty)", true, ! stageCollapsed && curH == 0);
    m.addItem (11, "Compact (90 px)", true, ! stageCollapsed && curH == 90);
    m.addItem (12, "Medium (150 px)", true, ! stageCollapsed && curH == 150);
    m.addItem (13, "Large (220 px)", true, ! stageCollapsed && curH == 220);
    m.addItem (14, "Tall (300 px)", true, ! stageCollapsed && curH == 300);
    m.addItem (15, stageCollapsed ? "Show Preview Window" : "Hide Preview Window", true, stageCollapsed);
    m.addItem (16, "Open Pop-Out Cinema Window...");

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (previewQualityBtn),
        [safe = juce::Component::SafePointer<MediaPlayerPanel> (this)] (int id)
        {
            if (! safe || id == 0)
                return;
            if (id >= 1 && id <= 5)
            {
                safe->player.previewQuality.store (id - 1, std::memory_order_relaxed);
                safe->refresh();
                if (safe->onChanged) safe->onChanged();
                return;
            }
            if (id == 10 || (id >= 11 && id <= 14))
            {
                const int heights[] { 0, 90, 150, 220, 300 };
                safe->stageCollapsed = false;
                safe->collapseStageButton.setButtonText ("Hide");
                safe->player.previewHeightPx.store (heights[id - 10], std::memory_order_relaxed);
                safe->resized();
                safe->repaint();
                if (safe->onChanged) safe->onChanged();
                return;
            }
            if (id == 15)
            {
                safe->stageCollapsed = ! safe->stageCollapsed;
                safe->collapseStageButton.setButtonText (safe->stageCollapsed ? "Show" : "Hide");
                safe->resized();
                safe->repaint();
                return;
            }
            if (id == 16)
                safe->openCinemaWindow();
        });
}

void MediaPlayerPanel::mouseMove (const juce::MouseEvent& e)
{
    const bool resHov = getStageResizeZone().contains (e.getPosition());
    const bool hov = ! resHov && stageBounds.contains (e.getPosition());
    if (resHov != stageResizeHovered)
    {
        stageResizeHovered = resHov;
        setMouseCursor (resHov ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
        repaint (stageBounds.expanded (0, 6));
    }
    if (hov != stageHovered) { stageHovered = hov; repaint (stageBounds); }
}

void MediaPlayerPanel::mouseExit (const juce::MouseEvent&)
{
    if (stageResizeHovered && ! draggingStageResize)
    {
        stageResizeHovered = false;
        setMouseCursor (juce::MouseCursor::NormalCursor);
        repaint (stageBounds.expanded (0, 6));
    }
    if (stageHovered) { stageHovered = false; repaint (stageBounds); }
}

void MediaPlayerPanel::mouseDown (const juce::MouseEvent& e)
{
    for (int c = 0; c < 4; ++c)
    {
        if (e.eventComponent == &cueButtons[(size_t) c])
        {
            if (e.mods.isPopupMenu())
            {
                cueRightClickSuppress[(size_t) c] = true;
                if (const auto tr = player.getActiveTrack())
                {
                    player.setTrackHotCue (tr->id, c, -1.0);
                    if (onChanged) onChanged();
                    refresh();
                }
                return;
            }
            cueRightClickSuppress[(size_t) c] = false;
            return;
        }
    }
    if (! stageCollapsed && getStageResizeZone().contains (e.getPosition()))
    {
        if (e.getNumberOfClicks() >= 2)
        {
            player.previewHeightPx.store (0, std::memory_order_relaxed);
            resized();
            repaint();
            if (onChanged) onChanged();
        }
        else
        {
            draggingStageResize = true;
            stageResizeDragStartY = e.y;
            stageResizeStartH = stageBounds.getHeight();
        }
        return;
    }
    if (stageBounds.contains (e.getPosition()))
    {
        if (e.mods.isPopupMenu())
            showPreviewOptionsMenu();
        else if (e.getNumberOfClicks() >= 2)
            openCinemaWindow();
        else if (player.getActiveTrack().has_value())
            player.togglePlayPause();
        else
            promptAddFiles();
    }
    else if (! viewingQueue && listModel->getNumRows() == 0 && listFrame.contains (e.getPosition()))
    {
        promptAddFiles();
    }
}

void MediaPlayerPanel::mouseDrag (const juce::MouseEvent& e)
{
    if (draggingStageResize)
    {
        const int maxH = juce::jmax (110, getHeight() - 320);
        const int nextH = juce::jlimit (72, maxH, stageResizeStartH + (e.y - stageResizeDragStartY));
        player.previewHeightPx.store (nextH, std::memory_order_relaxed);
        resized();
        repaint();
    }
}

void MediaPlayerPanel::mouseUp (const juce::MouseEvent&)
{
    if (draggingStageResize)
    {
        draggingStageResize = false;
        setMouseCursor (stageResizeHovered ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
        if (onChanged) onChanged();
        repaint (stageBounds.expanded (0, 6));
    }
}

//==============================================================================
MiniNowPlayingBar::MiniNowPlayingBar (MixerEngine& eng, std::function<void()> switchToMediaTab)
    : engine (eng), onActivateMedia (std::move (switchToMediaTab))
{
    makeClickable (playBtn);
    makeClickable (nextBtn);
    setGlyph (nextBtn, "next", "Next track");
    makeLamp (playBtn, "accent");
    playBtn.onClick = [this] { engine.getMediaPlayer().togglePlayPause(); };
    nextBtn.onClick = [this] { engine.getMediaPlayer().next (true); };
    addAndMakeVisible (playBtn);
    addAndMakeVisible (nextBtn);
    startTimerHz (8);
}

void MiniNowPlayingBar::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto& mp = engine.getMediaPlayer();
    const auto tr = mp.getActiveTrack();
    g.setColour (t.selBg);
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 5.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 5.0f, 1.0f);

    if (tr && (tr->artwork.isValid() || tr->hasVideo))
    {
        auto img = tr->hasVideo ? mp.getVideoFrames().getFrame() : juce::Image();
        if (! img.isValid())
            img = tr->artwork;
        if (img.isValid())
            g.drawImageWithin (img, thumbArea.getX(), thumbArea.getY(), thumbArea.getWidth(), thumbArea.getHeight(),
                               juce::RectanglePlacement::centred);
        else
        {
            g.setColour (t.meterWell);
            g.fillRoundedRectangle (thumbArea.toFloat(), 3.0f);
        }
    }

    g.setColour (t.text);
    g.setFont (Theme::ui (11.5f, true));
    const auto top = textArea.withHeight (16);
    g.drawText (tr ? tr->title : "Media Player", top, juce::Justification::centredLeft, true);

    g.setColour (t.textDim);
    g.setFont (Theme::mono (9.5f));
    const auto bot = textArea.withTrimmedTop (16);
    juce::String subTxt ("Click to open Media");
    if (tr)
    {
        if (tr->isStreamUrl && mp.isResolvingActiveTrack())
            subTxt = "Loading stream media...";
        else if (tr->isStreamUrl && tr->durationSec <= 0.0)
            subTxt = formatSec (mp.getPositionSeconds()) + " / LIVE";
        else
            subTxt = formatSec (MediaPlayer::elapsedSeconds (*tr, mp.getPositionSeconds())) + " / " + formatSec (MediaPlayer::effectiveDuration (*tr));
    }
    g.drawText (subTxt, bot, juce::Justification::centredLeft, true);
}

void MiniNowPlayingBar::resized()
{
    auto r = getLocalBounds().reduced (6, 4);
    nextBtn.setBounds (r.removeFromRight (28));
    r.removeFromRight (3);
    playBtn.setBounds (r.removeFromRight (44));
    r.removeFromRight (6);
    thumbArea = r.removeFromLeft (28);
    r.removeFromLeft (6);
    textArea = r;
}

void MiniNowPlayingBar::mouseUp (const juce::MouseEvent& e)
{
    if (textArea.contains (e.getPosition()) || thumbArea.contains (e.getPosition()))
        if (onActivateMedia) onActivateMedia();
}

void MiniNowPlayingBar::timerCallback()
{
    if (! isShowing()) return;
    const auto& mp = engine.getMediaPlayer();
    const bool p = mp.isPlaying();
    const auto tr = mp.getActiveTrack();
    const auto title = tr ? tr->title : juce::String();
    if (p != wasPlaying || title != lastTitle)
    {
        wasPlaying = p;
        lastTitle = title;
        playBtn.setButtonText (p ? "||" : ">");
        playBtn.setToggleState (p, juce::dontSendNotification);
    }
    if (isShowing())
        repaint();
}
