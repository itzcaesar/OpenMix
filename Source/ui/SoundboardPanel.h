#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

// The soundboard, in the sidebar right of the desk: name, page keys (A-D, 10 pads each), the
// page's 10 pads in a 2 x 5 grid beside the meter, then volume, the buses it plays on, Browse
// and Stop all. Wider than tall, it lays out as a bar instead. Audio files dropped on a pad
// load into it.
class SoundboardPanel : public juce::Component,
                        public juce::FileDragAndDropTarget,
                        public juce::DragAndDropTarget,
                        private juce::Timer
{
public:
    explicit SoundboardPanel (MixerEngine&);
    ~SoundboardPanel() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void refresh();
    int getPage() const noexcept { return page; }

    // Keys 1-9 and 0 play the current page's pads (also called by the main window). releaseKeys()
    // ends Hold pads whose key was let go; call it from keyStateChanged.
    bool pressKey (const juce::KeyPress&);
    void releaseKeys();

    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int x, int y) override;
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;
    std::function<void()> onChanged;   // something worth saving changed
    std::function<void (int targetPad, int page)> onOpenBrowser;   // open Myinstants / cache browser
    std::function<void (const juce::String& trackId, int padIndex)> onDropMediaTrack;

    static int barHeight() { return 112; }   // room for name, page keys and Stop all
    static constexpr int minWidth = 720;
    void setSidebarMode (bool inSidebar);
    int preferredHeight (int width) const;   // the sidebar (column) layout at this width

private:
    class Pad;
    void timerCallback() override;
    void loadPad (int pad);
    void showPadMenu (int pad);
    void renamePad (int pad);
    void showPadVolume (int pad);
    void showPadEditor (int pad);
    void setPage (int page);
    int padAt (int slot) const noexcept { return page * Soundboard::padsPerPage + slot; }

    MixerEngine& engine;
    Soundboard& board;
    TapeLabel tape { false };
    std::vector<std::unique_ptr<Pad>> pads;
    DbSlider volume { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };
    LevelMeter meter;
    std::array<StripKey, kNumBuses> sendButtons;
    juce::TextButton browseButton { "Browse" };
    juce::TextButton stopButton { "Stop all" };
    std::array<StripKey, Soundboard::numPads / Soundboard::padsPerPage> pageButtons;
    int page = 0;
    bool sidebarMode = false;
    int dragHoverPad = -1;
    std::array<int, Soundboard::padsPerPage> keyHeld {};    // pad index + 1 while its key (1-9, 0) is down (ignores key repeat)
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> padsLegend, volumeLegend, sendsLegend;
};
