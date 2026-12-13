#pragma once

#include <JuceHeader.h>
#include <functional>
#include <vector>

struct CommandPaletteItem
{
    juce::String category;
    juce::String title;
    juce::String detail;
    std::function<void()> run;
};

// Keyboard-first fuzzy command launcher overlay (Ctrl+K).
// Searches Scenes, Media Player tracks/transport, Soundboard pads, Strip/Bus controls, and App actions.
class CommandPalette : public juce::Component, private juce::KeyListener
{
public:
    explicit CommandPalette (std::vector<CommandPaletteItem> items, std::function<void()> onDismiss);
    ~CommandPalette() override;   // in the .cpp, where ResultList is complete

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    bool keyPressed (const juce::KeyPress&, juce::Component*) override;
    void visibilityChanged() override;

    void focusSearch();

    // Pure matching & ranking helpers (exposed cleanly for unit testing).
    static int fuzzyScore (const juce::String& query, const juce::String& text);
    static std::vector<int> rankItems (const std::vector<CommandPaletteItem>& all, const juce::String& query);

private:
    class ResultList;

    void rebuildFilter();
    void executeSelected();
    void dismiss();

    std::vector<CommandPaletteItem> allItems;
    std::vector<int> filteredIndices;
    std::function<void()> dismissCb;

    juce::TextEditor searchBox;
    std::unique_ptr<ResultList> list;
    juce::Rectangle<int> modalCard;
};
