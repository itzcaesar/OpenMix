#pragma once

#include <JuceHeader.h>
#include "app/UpdateChecker.h"

// Scrollable rich Markdown viewer used by UpdatePanel for GitHub release notes.
class MarkdownView : public juce::Component
{
public:
    struct Span
    {
        enum Style { Plain, Bold, Italic, Code, Link };
        Style style = Plain;
        juce::String text;
        juce::String url;
    };

    struct Block
    {
        enum Type { Heading, Paragraph, Bullet, Numbered, Quote, CodeBlock, Rule };
        Type type = Paragraph;
        int level = 1;       // 1..4 for Heading
        int ordinal = 0;     // 1..N for Numbered
        bool isTask = false; // - [ ] / - [x]
        bool checked = false;
        juce::String rawText;
        std::vector<Span> spans;
    };

    MarkdownView();
    ~MarkdownView() override = default;

    void setMarkdown (const juce::String& markdown);
    static std::vector<Block> parseMarkdown (const juce::String& markdown);
    static std::vector<Span> parseInline (const juce::String& text);

    void resized() override;
    void lookAndFeelChanged() override;

private:
    class Content;
    juce::Viewport viewport;
    std::unique_ptr<Content> content;
};

// Dialog content shown when the user clicks the Update button or checks from Settings.
class UpdatePanel : public juce::Component
{
public:
    UpdatePanel (const UpdateReleaseInfo& release, std::function<void()> onClose);
    ~UpdatePanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int preferredWidth  = 580;
    static constexpr int preferredHeight = 470;

private:
    UpdateReleaseInfo release;
    UpdateInstaller installer;
    std::function<void()> closeCallback;

    double progressValue = -1.0;
    juce::ProgressBar progressBar { progressValue };
    MarkdownView notesView;
    juce::Label statusLabel;
    juce::TextButton copyNotesButton { "Copy" };
    juce::TextButton installButton { "Download & install" };
    juce::TextButton browserButton { "Release page" };
    juce::TextButton closeButton   { "Later" };

    bool installing = false;
    bool failed = false;
    bool usingInstallerPackage = false;
    juce::String packageLabel;
    juce::String statusBadge { "UPDATE AVAILABLE" };
    juce::Rectangle<int> heroCard, iconArea, titleArea, badgeArea, metaArea, packageChipArea,
                         notesCard, notesHeader, notesLegend;
};
