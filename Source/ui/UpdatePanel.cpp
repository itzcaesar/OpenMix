#include "ui/UpdatePanel.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

namespace
{
    void appendPlainWithAutoLinks (std::vector<MarkdownView::Span>& out, const juce::String& segment)
    {
        if (segment.isEmpty())
            return;

        int pos = 0;
        while (pos < segment.length())
        {
            const int httpsIdx = segment.indexOf (pos, "https://");
            const int httpIdx  = segment.indexOf (pos, "http://");
            int nextUrl = -1;
            if (httpsIdx >= 0 && httpIdx >= 0) nextUrl = juce::jmin (httpsIdx, httpIdx);
            else                               nextUrl = juce::jmax (httpsIdx, httpIdx);

            if (nextUrl < 0)
            {
                out.push_back ({ MarkdownView::Span::Plain, segment.substring (pos), {} });
                break;
            }

            if (nextUrl > pos)
                out.push_back ({ MarkdownView::Span::Plain, segment.substring (pos, nextUrl), {} });

            int end = nextUrl;
            while (end < segment.length() && ! juce::CharacterFunctions::isWhitespace (segment[end]))
                ++end;
            while (end > nextUrl && juce::String (".,;:)!?'\"]").containsChar (segment[end - 1]))
                --end;

            const auto url = segment.substring (nextUrl, end);
            out.push_back ({ MarkdownView::Span::Link, url, url });
            pos = end;
        }
    }

    juce::String formatPackageSize (juce::int64 bytes)
    {
        if (bytes <= 0)
            return {};
        return juce::String ((double) bytes / (1024.0 * 1024.0), 1) + " MB";
    }
}

std::vector<MarkdownView::Span> MarkdownView::parseInline (const juce::String& text)
{
    std::vector<Span> out;
    juce::String plain;
    auto flushPlain = [&]
    {
        if (plain.isNotEmpty())
        {
            appendPlainWithAutoLinks (out, plain);
            plain.clear();
        }
    };

    const int n = text.length();
    int i = 0;
    while (i < n)
    {
        const juce::juce_wchar ch = text[i];

        if (ch == '\\' && i + 1 < n)
        {
            plain << text[i + 1];
            i += 2;
            continue;
        }

        // Inline code: `...`
        if (ch == '`')
        {
            const int close = text.indexOfChar (i + 1, '`');
            if (close > i + 1)
            {
                flushPlain();
                out.push_back ({ Span::Code, text.substring (i + 1, close), {} });
                i = close + 1;
                continue;
            }
        }

        // Markdown link: [label](url) (and skip optional leading '!' of image badges gracefully)
        if (ch == '[' || (ch == '!' && i + 1 < n && text[i + 1] == '['))
        {
            const int openBracket = (ch == '!') ? i + 1 : i;
            const int closeBracket = text.indexOfChar (openBracket + 1, ']');
            if (closeBracket > openBracket && closeBracket + 1 < n && text[closeBracket + 1] == '(')
            {
                const int closeParen = text.indexOfChar (closeBracket + 2, ')');
                if (closeParen > closeBracket + 2)
                {
                    flushPlain();
                    const auto label = text.substring (openBracket + 1, closeBracket);
                    const auto url   = text.substring (closeBracket + 2, closeParen).trim();
                    if (url.startsWithIgnoreCase ("https://") || url.startsWithIgnoreCase ("http://"))
                        out.push_back ({ Span::Link, label.isNotEmpty() ? label : url, url });
                    else
                        out.push_back ({ Span::Plain, label, {} });
                    i = closeParen + 1;
                    continue;
                }
            }
        }

        // Bold: **...** or __...__
        if ((ch == '*' || ch == '_') && i + 1 < n && text[i + 1] == ch)
        {
            const juce::String marker = (ch == '*') ? "**" : "__";
            const int close = text.indexOf (i + 2, marker);
            if (close > i + 2)
            {
                flushPlain();
                out.push_back ({ Span::Bold, text.substring (i + 2, close), {} });
                i = close + 2;
                continue;
            }
        }

        // Italic: *...* or _..._ (avoid snake_case underscores in the middle of identifiers)
        if (ch == '*' || (ch == '_' && (i == 0 || juce::CharacterFunctions::isWhitespace (text[i - 1]))))
        {
            const int close = text.indexOfChar (i + 1, ch);
            if (close > i + 1 && ! juce::CharacterFunctions::isWhitespace (text[close - 1]))
            {
                flushPlain();
                out.push_back ({ Span::Italic, text.substring (i + 1, close), {} });
                i = close + 1;
                continue;
            }
        }

        plain << ch;
        ++i;
    }
    flushPlain();
    return out;
}

std::vector<MarkdownView::Block> MarkdownView::parseMarkdown (const juce::String& markdown)
{
    std::vector<Block> blocks;
    juce::StringArray lines;
    lines.addLines (markdown.replace ("\r\n", "\n").replaceCharacter ('\r', '\n'));

    bool inCodeBlock = false;
    juce::String codeAccum;
    juce::String paraAccum;

    auto flushPara = [&]
    {
        const auto trimmed = paraAccum.trim();
        if (trimmed.isNotEmpty())
        {
            Block b;
            b.type = Block::Paragraph;
            b.rawText = trimmed;
            b.spans = parseInline (trimmed);
            blocks.push_back (std::move (b));
        }
        paraAccum.clear();
    };

    for (const auto& rawLine : lines)
    {
        const auto trimmed = rawLine.trim();

        if (trimmed.startsWith ("```") || trimmed.startsWith ("~~~"))
        {
            flushPara();
            if (! inCodeBlock)
            {
                inCodeBlock = true;
                codeAccum.clear();
            }
            else
            {
                Block b;
                b.type = Block::CodeBlock;
                b.rawText = codeAccum.trimEnd();
                blocks.push_back (std::move (b));
                codeAccum.clear();
                inCodeBlock = false;
            }
            continue;
        }

        if (inCodeBlock)
        {
            if (codeAccum.isNotEmpty())
                codeAccum << "\n";
            codeAccum << rawLine;
            continue;
        }

        if (trimmed.isEmpty())
        {
            flushPara();
            continue;
        }

        // Horizontal rule: ---, ***, ___
        if (trimmed.length() >= 3)
        {
            const auto noSpaces = trimmed.removeCharacters (" ");
            if (noSpaces.containsOnly ("-") || noSpaces.containsOnly ("*") || noSpaces.containsOnly ("_"))
            {
                flushPara();
                Block b;
                b.type = Block::Rule;
                blocks.push_back (std::move (b));
                continue;
            }
        }

        // Heading: # .. ####
        if (trimmed.startsWithChar ('#'))
        {
            int level = 0;
            while (level < trimmed.length() && level < 4 && trimmed[level] == '#')
                ++level;
            if (level > 0 && level < trimmed.length() && trimmed[level] == ' ')
            {
                flushPara();
                Block b;
                b.type = Block::Heading;
                b.level = level;
                b.rawText = trimmed.substring (level + 1).trim();
                b.spans = parseInline (b.rawText);
                blocks.push_back (std::move (b));
                continue;
            }
        }

        // Blockquote: > ...
        if (trimmed.startsWithChar ('>'))
        {
            flushPara();
            Block b;
            b.type = Block::Quote;
            b.rawText = trimmed.substring (1).trimStart();
            b.spans = parseInline (b.rawText);
            blocks.push_back (std::move (b));
            continue;
        }

        // Unordered list item (- / * / + ) or task checkbox (- [x] / - [ ] )
        if (trimmed.length() >= 2 && (trimmed[0] == '-' || trimmed[0] == '*' || trimmed[0] == '+') && trimmed[1] == ' ')
        {
            flushPara();
            Block b;
            b.type = Block::Bullet;
            auto rest = trimmed.substring (2).trimStart();
            if (rest.startsWithIgnoreCase ("[x] "))
            {
                b.isTask = true;
                b.checked = true;
                rest = rest.substring (4).trimStart();
            }
            else if (rest.startsWith ("[ ] "))
            {
                b.isTask = true;
                b.checked = false;
                rest = rest.substring (4).trimStart();
            }
            b.rawText = rest;
            b.spans = parseInline (rest);
            blocks.push_back (std::move (b));
            continue;
        }

        // Ordered list item: 1. ...
        {
            int digits = 0;
            while (digits < trimmed.length() && juce::CharacterFunctions::isDigit (trimmed[digits]))
                ++digits;
            if (digits > 0 && digits + 1 < trimmed.length() && trimmed[digits] == '.' && trimmed[digits + 1] == ' ')
            {
                flushPara();
                Block b;
                b.type = Block::Numbered;
                b.ordinal = trimmed.substring (0, digits).getIntValue();
                b.rawText = trimmed.substring (digits + 2).trimStart();
                b.spans = parseInline (b.rawText);
                blocks.push_back (std::move (b));
                continue;
            }
        }

        if (paraAccum.isNotEmpty())
            paraAccum << " ";
        paraAccum << trimmed;
    }

    if (inCodeBlock && codeAccum.isNotEmpty())
    {
        Block b;
        b.type = Block::CodeBlock;
        b.rawText = codeAccum.trimEnd();
        blocks.push_back (std::move (b));
    }
    flushPara();
    return blocks;
}

class MarkdownView::Content final : public juce::Component, public juce::SettableTooltipClient
{
public:
    Content() { setInterceptsMouseClicks (true, false); }

    void setBlocks (std::vector<Block> nextBlocks)
    {
        blocks = std::move (nextBlocks);
        layoutForWidth (juce::jmax (120, getWidth()));
    }

    void layoutForWidth (int width)
    {
        visualLines.clear();
        boxRegions.clear();
        ruleYs.clear();
        linkHits.clear();

        constexpr float padX = 12.0f;
        const float maxW = juce::jmax (80.0f, (float) width - padX * 2.0f);
        float y = 10.0f;

        auto fontForSpan = [] (const Span& s, float basePt, bool headingBold)
        {
            if (s.style == Span::Code)
                return Theme::mono (basePt - 1.0f);
            if (headingBold || s.style == Span::Bold)
                return Theme::ui (basePt, true);
            if (s.style == Span::Italic)
                return Theme::ui (basePt).italicised();
            return Theme::ui (basePt);
        };

        auto layoutSpans = [&] (const std::vector<Span>& spans, float startX, float availW, float basePt,
                                float lineH, bool headingBold, juce::Colour defaultCol, float& ioY)
        {
            float x = startX;
            VisualLine curLine;
            curLine.y = ioY;
            curLine.height = lineH;

            auto commitLine = [&]
            {
                if (! curLine.segments.empty())
                {
                    visualLines.push_back (std::move (curLine));
                    curLine = VisualLine {};
                    ioY += lineH;
                    curLine.y = ioY;
                    curLine.height = lineH;
                }
                x = startX;
            };

            for (const auto& s : spans)
            {
                const auto f = fontForSpan (s, basePt, headingBold);
                const bool isCode = (s.style == Span::Code);
                const bool isLink = (s.style == Span::Link);
                const float padChip = isCode ? 5.0f : 0.0f;

                // Split span into whitespace-preserving tokens for clean wrapping.
                juce::StringArray tokens;
                int p = 0;
                const juce::String& txt = s.text;
                while (p < txt.length())
                {
                    int end = p;
                    if (juce::CharacterFunctions::isWhitespace (txt[p]))
                    {
                        while (end < txt.length() && juce::CharacterFunctions::isWhitespace (txt[end]))
                            ++end;
                    }
                    else
                    {
                        while (end < txt.length() && ! juce::CharacterFunctions::isWhitespace (txt[end]))
                            ++end;
                    }
                    tokens.add (txt.substring (p, end));
                    p = end;
                }

                for (const auto& tok : tokens)
                {
                    const bool isWs = tok.trim().isEmpty();
                    if (isWs && x <= startX + 0.5f && ! isCode)
                        continue;

                    const float tokW = juce::GlyphArrangement::getStringWidth (f, tok) + padChip * 2.0f;
                    if (! isWs && x > startX + 0.5f && (x - startX) + tokW > availW)
                        commitLine();

                    Segment seg;
                    seg.x = x;
                    seg.w = juce::jmax (1.0f, tokW);
                    seg.text = tok;
                    seg.font = f;
                    seg.style = s.style;
                    seg.url = s.url;
                    seg.colour = defaultCol;
                    curLine.segments.push_back (seg);

                    if (isLink && seg.url.isNotEmpty())
                        linkHits.push_back ({ { x, ioY, seg.w, lineH }, seg.url });

                    x += seg.w;
                }
            }
            if (! curLine.segments.empty())
            {
                visualLines.push_back (std::move (curLine));
                ioY += lineH;
            }
        };

        for (size_t idx = 0; idx < blocks.size(); ++idx)
        {
            const auto& b = blocks[idx];
            if (idx > 0)
                y += (b.type == Block::Heading ? 10.0f : 4.0f);

            switch (b.type)
            {
                case Block::Rule:
                    y += 4.0f;
                    ruleYs.push_back ({ y, false });
                    y += 8.0f;
                    break;

                case Block::Heading:
                {
                    const float pt = b.level == 1 ? 16.5f : b.level == 2 ? 14.5f : b.level == 3 ? 13.0f : 12.5f;
                    const float lh = pt + 6.0f;
                    layoutSpans (b.spans, padX, maxW, pt, lh, true, juce::Colour {}, y);
                    if (b.level <= 2)
                    {
                        y += 3.0f;
                        ruleYs.push_back ({ y, true });
                        y += 4.0f;
                    }
                    break;
                }

                case Block::Paragraph:
                    layoutSpans (b.spans, padX, maxW, 12.5f, 18.5f, false, juce::Colour {}, y);
                    break;

                case Block::Bullet:
                {
                    const float startY = y;
                    layoutSpans (b.spans, padX + 18.0f, maxW - 18.0f, 12.5f, 18.5f, false, juce::Colour {}, y);
                    BoxRegion marker;
                    marker.kind = b.isTask ? (b.checked ? BoxRegion::TaskChecked : BoxRegion::TaskUnchecked) : BoxRegion::BulletDot;
                    marker.rect = { padX, startY, 16.0f, 18.5f };
                    boxRegions.push_back (marker);
                    break;
                }

                case Block::Numbered:
                {
                    const float startY = y;
                    layoutSpans (b.spans, padX + 24.0f, maxW - 24.0f, 12.5f, 18.5f, false, juce::Colour {}, y);
                    BoxRegion marker;
                    marker.kind = BoxRegion::Ordinal;
                    marker.ordinal = b.ordinal;
                    marker.rect = { padX, startY, 20.0f, 18.5f };
                    boxRegions.push_back (marker);
                    break;
                }

                case Block::Quote:
                {
                    const float startY = y;
                    y += 4.0f;
                    layoutSpans (b.spans, padX + 14.0f, maxW - 20.0f, 12.0f, 18.0f, false, juce::Colour {}, y);
                    y += 4.0f;
                    boxRegions.push_back ({ BoxRegion::QuoteBox, { padX, startY, maxW, y - startY }, 0 });
                    break;
                }

                case Block::CodeBlock:
                {
                    const float startY = y;
                    y += 6.0f;
                    juce::StringArray codeLines;
                    codeLines.addLines (b.rawText);
                    const auto mono = Theme::mono (11.5f);
                    for (const auto& cl : codeLines)
                    {
                        VisualLine vl;
                        vl.y = y;
                        vl.height = 17.0f;
                        Segment seg;
                        seg.x = padX + 10.0f;
                        seg.w = maxW - 20.0f;
                        seg.text = cl;
                        seg.font = mono;
                        seg.style = Span::Code;
                        seg.isBlockCode = true;
                        vl.segments.push_back (std::move (seg));
                        visualLines.push_back (std::move (vl));
                        y += 17.0f;
                    }
                    y += 6.0f;
                    boxRegions.push_back ({ BoxRegion::CodeBox, { padX, startY, maxW, y - startY }, 0 });
                    break;
                }
            }
        }

        totalHeight = (int) std::ceil (y + 10.0f);
        if (width > 0)
            setSize (width, juce::jmax (totalHeight, 40));
        repaint();
    }

    int getContentHeight() const noexcept { return totalHeight; }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::p();
        g.fillAll (t.well);

        for (const auto& box : boxRegions)
        {
            if (box.kind == BoxRegion::CodeBox)
            {
                g.setColour (t.window.withAlpha (0.85f));
                g.fillRoundedRectangle (box.rect, 5.0f);
                g.setColour (t.line);
                g.drawRoundedRectangle (box.rect, 5.0f, 1.0f);
            }
            else if (box.kind == BoxRegion::QuoteBox)
            {
                g.setColour (t.panel.withAlpha (0.75f));
                g.fillRoundedRectangle (box.rect, 4.0f);
                g.setColour (t.accent);
                g.fillRect (box.rect.getX(), box.rect.getY(), 3.0f, box.rect.getHeight());
            }
            else if (box.kind == BoxRegion::BulletDot)
            {
                g.setColour (t.accent);
                g.fillEllipse (box.rect.getX() + 6.0f, box.rect.getY() + 7.0f, 5.0f, 5.0f);
            }
            else if (box.kind == BoxRegion::TaskChecked || box.kind == BoxRegion::TaskUnchecked)
            {
                const juce::Rectangle<float> cb (box.rect.getX() + 3.0f, box.rect.getY() + 3.5f, 11.0f, 11.0f);
                g.setColour (box.kind == BoxRegion::TaskChecked ? t.accent : t.panel);
                g.fillRoundedRectangle (cb, 2.5f);
                g.setColour (box.kind == BoxRegion::TaskChecked ? t.accent : t.controlEdge);
                g.drawRoundedRectangle (cb, 2.5f, 1.0f);
                if (box.kind == BoxRegion::TaskChecked)
                {
                    g.setColour (t.onAccent);
                    g.drawLine (cb.getX() + 2.5f, cb.getCentreY(), cb.getCentreX() - 0.5f, cb.getBottom() - 2.5f, 1.6f);
                    g.drawLine (cb.getCentreX() - 0.5f, cb.getBottom() - 2.5f, cb.getRight() - 2.5f, cb.getY() + 2.8f, 1.6f);
                }
            }
            else if (box.kind == BoxRegion::Ordinal)
            {
                g.setFont (Theme::mono (11.5f));
                g.setColour (t.accent);
                g.drawText (juce::String (box.ordinal) + ".", box.rect.toNearestInt(), juce::Justification::centredRight);
            }
        }

        for (const auto& r : ruleYs)
        {
            g.setColour (r.subtle ? t.line.withAlpha (0.55f) : t.line);
            g.fillRect (12.0f, r.y, juce::jmax (10.0f, (float) getWidth() - 24.0f), 1.0f);
        }

        for (const auto& vl : visualLines)
        {
            for (const auto& seg : vl.segments)
            {
                if (seg.style == Span::Code && ! seg.isBlockCode)
                {
                    const juce::Rectangle<float> pill (seg.x, vl.y + 2.0f, seg.w, vl.height - 4.0f);
                    g.setColour (t.panel);
                    g.fillRoundedRectangle (pill, 3.5f);
                    g.setColour (t.line);
                    g.drawRoundedRectangle (pill, 3.5f, 0.8f);
                }

                juce::Colour col = t.text;
                if (seg.style == Span::Link)
                    col = t.accent;
                else if (seg.style == Span::Code)
                    col = t.text;
                else if (seg.font.getHeight() > 13.5f)
                    col = t.text;

                if (seg.style == Span::Link)
                {
                    const bool isHovered = hoveredUrl.isNotEmpty() && hoveredUrl == seg.url;
                    g.setFont (isHovered ? seg.font.withStyle (juce::Font::underlined) : seg.font);
                }
                else
                {
                    g.setFont (seg.font);
                }
                g.setColour (col);
                const float drawX = (seg.style == Span::Code && ! seg.isBlockCode) ? seg.x + 5.0f : seg.x;
                g.drawText (seg.text, juce::Rectangle<float> (drawX, vl.y, seg.w, vl.height),
                            juce::Justification::centredLeft, false);
            }
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        juce::String found;
        for (const auto& h : linkHits)
            if (h.bounds.contains (e.position))
            {
                found = h.url;
                break;
            }
        if (found != hoveredUrl)
        {
            hoveredUrl = found;
            setMouseCursor (hoveredUrl.isNotEmpty() ? juce::MouseCursor::PointingHandCursor
                                                   : juce::MouseCursor::NormalCursor);
            setTooltip (hoveredUrl);
            repaint();
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (hoveredUrl.isNotEmpty())
        {
            hoveredUrl.clear();
            setMouseCursor (juce::MouseCursor::NormalCursor);
            setTooltip ({});
            repaint();
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown())
            return;
        for (const auto& h : linkHits)
            if (h.bounds.contains (e.position))
            {
                juce::URL (h.url).launchInDefaultBrowser();
                break;
            }
    }

private:
    struct Segment
    {
        float x = 0.0f, w = 0.0f;
        juce::String text, url;
        juce::Font font { Theme::ui (12.5f) };
        Span::Style style = Span::Plain;
        juce::Colour colour;
        bool isBlockCode = false;
    };
    struct VisualLine
    {
        float y = 0.0f, height = 18.0f;
        std::vector<Segment> segments;
    };
    struct BoxRegion
    {
        enum Kind { CodeBox, QuoteBox, BulletDot, TaskChecked, TaskUnchecked, Ordinal } kind = CodeBox;
        juce::Rectangle<float> rect;
        int ordinal = 0;
    };
    struct RuleLine { float y = 0.0f; bool subtle = false; };
    struct LinkHit { juce::Rectangle<float> bounds; juce::String url; };

    std::vector<Block> blocks;
    std::vector<VisualLine> visualLines;
    std::vector<BoxRegion> boxRegions;
    std::vector<RuleLine> ruleYs;
    std::vector<LinkHit> linkHits;
    juce::String hoveredUrl;
    int totalHeight = 40;
};

MarkdownView::MarkdownView()
{
    content = std::make_unique<Content>();
    viewport.setViewedComponent (content.get(), false);
    viewport.setScrollBarsShown (false, false, true, false);
    viewport.setScrollBarThickness (0);
    addAndMakeVisible (viewport);
}

void MarkdownView::setMarkdown (const juce::String& markdown)
{
    content->setBlocks (parseMarkdown (markdown));
    resized();
}

void MarkdownView::resized()
{
    viewport.setBounds (getLocalBounds());
    const int scrollW = viewport.getMaximumVisibleWidth();
    content->layoutForWidth (juce::jmax (120, scrollW > 0 ? scrollW : getWidth() - 10));
}

void MarkdownView::lookAndFeelChanged()
{
    resized();
    repaint();
}

//==============================================================================

UpdatePanel::UpdatePanel (const UpdateReleaseInfo& r, std::function<void()> onClose)
    : release (r), closeCallback (std::move (onClose))
{
    const juce::String rawNotes = release.notes.isNotEmpty() ? release.notes : "No release notes provided.";
    notesView.setMarkdown (rawNotes);
    addAndMakeVisible (notesView);

    usingInstallerPackage = UpdateChecker::isInstalledViaSetup() && release.installerUrl.isNotEmpty();
    const juce::int64 pkgBytes = usingInstallerPackage ? release.installerBytes : release.zipBytes;
    const auto pkgSize = formatPackageSize (pkgBytes);
    const juce::String dot = juce::String::fromUTF8 (" \xc2\xb7 ");

    if (release.hasDownload())
    {
        packageLabel = usingInstallerPackage
            ? ("Installer" + (pkgSize.isNotEmpty() ? (dot + pkgSize) : ""))
            : ("Portable ZIP" + (pkgSize.isNotEmpty() ? (dot + pkgSize) : ""));
        installButton.setButtonText (pkgSize.isNotEmpty() ? ("Download & install (" + pkgSize + ")")
                                                          : "Download & install");
    }
    else
    {
        packageLabel = "Manual download";
        installButton.setButtonText ("Download unavailable");
    }

    makeButtonVariant (copyNotesButton, "subtle");
    copyNotesButton.setTooltip ("Copy release notes as Markdown.");
    copyNotesButton.onClick = [this, rawNotes]
    {
        juce::SystemClipboard::copyTextToClipboard (rawNotes);
        copyNotesButton.setButtonText ("Copied");
        juce::Component::SafePointer<UpdatePanel> safe (this);
        juce::Timer::callAfterDelay (1200, [safe]
        {
            if (safe != nullptr)
                safe->copyNotesButton.setButtonText ("Copy");
        });
    };
    addAndMakeVisible (copyNotesButton);

    statusLabel.setFont (Theme::ui (12.0f));
    statusLabel.setColour (juce::Label::textColourId, Theme::p().textDim);
    const juce::String modeHint = usingInstallerPackage
        ? ("Ready to download " + release.installerName + " and restart OpenMix automatically.")
        : release.zipUrl.isNotEmpty()
            ? ("Ready to download portable archive " + release.zipName + " and restart automatically.")
            : "Automatic package not attached; open the release page to download manually.";
    statusLabel.setText (modeHint, juce::dontSendNotification);
    addAndMakeVisible (statusLabel);

    progressBar.setPercentageDisplay (true);
    addChildComponent (progressBar);

    makeLamp (installButton, "accent");
    installButton.setToggleState (true, juce::dontSendNotification);
    installButton.setClickingTogglesState (false);
    installButton.setEnabled (release.hasDownload());
    installButton.onClick = [this, pkgSize]
    {
        if (installing)
            return;
        installing = true;
        failed = false;
        statusBadge = "DOWNLOADING";
        installButton.setEnabled (false);
        installButton.setButtonText ("Downloading...");
        closeButton.setButtonText ("Cancel");
        progressValue = 0.0;
        progressBar.setVisible (true);
        statusLabel.setColour (juce::Label::textColourId, Theme::p().textDim);
        statusLabel.setText ("Connecting to GitHub...", juce::dontSendNotification);
        resized();
        repaint();

        installer.startDownloadAndInstall (release);
    };
    addAndMakeVisible (installButton);

    makeClickable (browserButton);
    browserButton.setTooltip ("Open release page on GitHub in your browser.");
    browserButton.onClick = [this] { juce::URL (release.pageUrl).launchInDefaultBrowser(); };
    addAndMakeVisible (browserButton);

    makeClickable (closeButton);
    closeButton.onClick = [this]
    {
        if (installing)
            installer.cancel();
        if (closeCallback)
            closeCallback();
    };
    addAndMakeVisible (closeButton);

    installer.onProgress = [this] (double p, juce::int64, juce::int64, const juce::String& status)
    {
        progressValue = p;
        statusLabel.setText (status, juce::dontSendNotification);
    };

    installer.onComplete = [this, pkgSize] (bool ok, const juce::String& message, bool shouldQuitNow)
    {
        installing = false;
        if (! ok)
        {
            failed = true;
            statusBadge = "UPDATE FAILED";
            installButton.setEnabled (release.hasDownload());
            installButton.setButtonText (pkgSize.isNotEmpty() ? ("Retry install (" + pkgSize + ")")
                                                              : "Retry install");
            closeButton.setButtonText ("Close");
            progressBar.setVisible (false);
            statusLabel.setColour (juce::Label::textColourId, Theme::p().mute);
            statusLabel.setText (message, juce::dontSendNotification);
            resized();
            repaint();
            return;
        }

        statusBadge = "INSTALLING";
        progressValue = 1.0;
        statusLabel.setColour (juce::Label::textColourId, Theme::p().meterLow);
        statusLabel.setText (message, juce::dontSendNotification);
        repaint();
        if (shouldQuitNow)
        {
            juce::Timer::callAfterDelay (120, []
            {
                if (auto* app = juce::JUCEApplication::getInstance())
                    app->systemRequestedQuit();
            });
        }
    };

    setSize (preferredWidth, preferredHeight);
}

UpdatePanel::~UpdatePanel()
{
    installer.cancel();
}

void UpdatePanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.window);

    // Top hero card
    g.setColour (t.panel);
    g.fillRoundedRectangle (heroCard.toFloat(), Theme::controlRadius + 2.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (heroCard.toFloat().reduced (0.5f), Theme::controlRadius + 2.0f, 1.0f);

    // App emblem badge on the left of the hero card
    {
        const auto emblem = iconArea.toFloat();
        g.setColour (t.accent);
        g.fillRoundedRectangle (emblem, 7.0f);
        g.setColour (t.onAccent);
        const float cx = emblem.getCentreX(), cy = emblem.getCentreY();
        for (int b = -1; b <= 1; ++b)
        {
            const float x = cx + (float) b * 6.5f;
            const float h = (b == 0) ? 16.0f : 11.0f;
            g.fillRoundedRectangle (x - 1.5f, cy - h * 0.5f, 3.0f, h, 1.5f);
        }
    }

    // Release title & live status badge pill
    g.setFont (Theme::ui (16.0f, true));
    g.setColour (t.text);
    const auto title = release.name.isNotEmpty() ? release.name : ("OpenMix " + release.version);
    g.drawText (title, titleArea, juce::Justification::centredLeft, true);

    {
        const auto pill = badgeArea.toFloat();
        const juce::Colour bg = failed ? t.mute : (statusBadge == "INSTALLING" ? t.meterLow : t.accent);
        g.setColour (bg.withAlpha (0.20f));
        g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
        g.setColour (bg.withAlpha (0.65f));
        g.drawRoundedRectangle (pill.reduced (0.5f), pill.getHeight() * 0.5f, 1.0f);
        g.setFont (Theme::ui (10.0f, true));
        g.setColour (bg);
        g.drawText (statusBadge, pill.toNearestInt(), juce::Justification::centred);
    }

    // Version comparison & date + package type chip
    const juce::String dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    const juce::String arrow = juce::String::fromUTF8 (" \xe2\x86\x92 ");
    juce::String meta = "v" + juce::String (JUCE_APPLICATION_VERSION_STRING) + arrow + release.version;
    if (release.publishedAt.isNotEmpty())
        meta += dot + release.publishedAt;
    g.setFont (Theme::mono (11.5f));
    g.setColour (t.textDim);
    g.drawText (meta, metaArea, juce::Justification::centredLeft, true);

    if (packageLabel.isNotEmpty())
    {
        const auto chip = packageChipArea.toFloat();
        g.setColour (t.well);
        g.fillRoundedRectangle (chip, 4.0f);
        g.setColour (t.line);
        g.drawRoundedRectangle (chip.reduced (0.5f), 4.0f, 1.0f);
        g.setFont (Theme::mono (10.5f));
        g.setColour (t.textDim);
        g.drawText (packageLabel, chip.toNearestInt(), juce::Justification::centred);
    }

    // Framed Markdown notes card
    g.setColour (t.well);
    g.fillRoundedRectangle (notesCard.toFloat(), Theme::controlRadius + 2.0f);
    g.setColour (t.panel);
    g.fillRoundedRectangle (notesHeader.toFloat(), Theme::controlRadius);
    g.setColour (t.line);
    g.drawRoundedRectangle (notesCard.toFloat().reduced (0.5f), Theme::controlRadius + 2.0f, 1.0f);
    g.fillRect (notesHeader.getX() + 1, notesHeader.getBottom(), notesHeader.getWidth() - 2, 1);

    Theme::drawLegend (g, "What's new", notesLegend);
}

void UpdatePanel::resized()
{
    auto r = getLocalBounds().reduced (14);

    heroCard = r.removeFromTop (66);
    {
        auto h = heroCard.reduced (12, 10);
        iconArea = h.removeFromLeft (44).withSizeKeepingCentre (38, 38);
        h.removeFromLeft (10);

        auto topRow = h.removeFromTop (24);
        badgeArea = topRow.removeFromRight (126).reduced (0, 2);
        topRow.removeFromRight (8);
        titleArea = topRow;

        h.removeFromTop (4);
        auto botRow = h;
        const int chipW = juce::jmax (110, juce::GlyphArrangement::getStringWidthInt (Theme::mono (10.5f), packageLabel) + 18);
        packageChipArea = botRow.removeFromRight (juce::jmin (chipW, botRow.getWidth() / 2));
        botRow.removeFromRight (8);
        metaArea = botRow;
    }
    r.removeFromTop (10);

    auto buttons = r.removeFromBottom (30);
    closeButton.setBounds (buttons.removeFromLeft (84));
    buttons.removeFromLeft (8);
    browserButton.setBounds (buttons.removeFromLeft (108));
    buttons.removeFromLeft (8);
    installButton.setBounds (buttons);

    r.removeFromBottom (10);
    if (progressBar.isVisible())
    {
        progressBar.setBounds (r.removeFromBottom (16));
        r.removeFromBottom (6);
    }
    statusLabel.setBounds (r.removeFromBottom (18));
    r.removeFromBottom (10);

    notesCard = r;
    auto innerNotes = notesCard.reduced (1);
    notesHeader = innerNotes.removeFromTop (28);
    {
        auto nh = notesHeader.reduced (10, 4);
        copyNotesButton.setBounds (nh.removeFromRight (64));
        nh.removeFromRight (8);
        notesLegend = nh;
    }
    innerNotes.removeFromTop (1);
    notesView.setBounds (innerNotes);
}
