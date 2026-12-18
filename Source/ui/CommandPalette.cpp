#include "ui/CommandPalette.h"
#include "ui/Theme.h"

// The model base comes first: ListBox's constructor reads the model it is given, so the model must
// already be built (the other order handed it uninitialised memory and crashed on open in v0.1.49).
class CommandPalette::ResultList : private juce::ListBoxModel, public juce::ListBox
{
public:
    explicit ResultList (CommandPalette& o) : juce::ListBox ("CommandPaletteList", this), owner (o)
    {
        setRowHeight (38);
        setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        setColour (juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
        if (auto* v = getViewport())
            v->setScrollBarsShown (false, false, true, false);
        setWantsKeyboardFocus (false);
    }

    int getNumRows() override { return (int) owner.filteredIndices.size(); }

    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool rowSelected) override
    {
        if (! juce::isPositiveAndBelow (row, (int) owner.filteredIndices.size()))
            return;
        const auto& t = Theme::p();
        const auto& item = owner.allItems[(size_t) owner.filteredIndices[(size_t) row]];

        auto area = juce::Rectangle<int> (0, 0, w, h).reduced (6, 2);
        if (rowSelected)
        {
            g.setColour (t.accent.withAlpha (0.20f));
            g.fillRoundedRectangle (area.toFloat(), 5.0f);
            g.setColour (t.accent);
            g.fillRoundedRectangle ((float) area.getX(), (float) area.getY() + 6.0f, 3.0f, (float) area.getHeight() - 12.0f, 1.5f);
        }

        auto inner = area.reduced (10, 4);
        if (item.category.isNotEmpty())
        {
            auto catBox = inner.removeFromLeft (92).reduced (2, 5);
            g.setColour (rowSelected ? t.accent.withAlpha (0.25f) : t.raised);
            g.fillRoundedRectangle (catBox.toFloat(), 4.0f);
            g.setColour (rowSelected ? t.accent : t.textDim);
            g.setFont (Theme::mono (10.0f));
            g.drawText (item.category, catBox, juce::Justification::centred, true);
            inner.removeFromLeft (8);
        }

        if (item.detail.isNotEmpty())
        {
            g.setColour (rowSelected ? t.text : t.textDim);
            g.setFont (Theme::mono (10.5f));
            g.drawText (item.detail, inner.removeFromRight (140), juce::Justification::centredRight, true);
            inner.removeFromRight (6);
        }

        g.setColour (rowSelected ? t.text : t.text);
        g.setFont (Theme::ui (13.0f, rowSelected));
        g.drawText (item.title, inner, juce::Justification::centredLeft, true);
    }

    void listBoxItemClicked (int row, const juce::MouseEvent&) override
    {
        selectRow (row);
        owner.executeSelected();
    }

private:
    CommandPalette& owner;
};

int CommandPalette::fuzzyScore (const juce::String& query, const juce::String& text)
{
    const auto q = query.trim().toLowerCase();
    if (q.isEmpty())
        return 1;

    const auto target = text.toLowerCase();
    const int exactIdx = target.indexOf (q);
    if (exactIdx >= 0)
        return 1000 - juce::jmin (400, exactIdx * 2);

    // Subsequence match with consecutive + word-boundary bonus.
    int qi = 0;
    int score = 0;
    int consecutive = 0;
    for (int ti = 0; ti < target.length() && qi < q.length(); ++ti)
    {
        if (target[ti] == q[qi])
        {
            ++qi;
            ++consecutive;
            score += 12 + consecutive * 8;
            if (ti == 0 || target[ti - 1] == ' ' || target[ti - 1] == ':' || target[ti - 1] == '-')
                score += 18;
        }
        else
        {
            consecutive = 0;
        }
    }
    return qi == q.length() ? score : -1;
}

std::vector<int> CommandPalette::rankItems (const std::vector<CommandPaletteItem>& all, const juce::String& query)
{
    const auto q = query.trim();
    std::vector<std::pair<int, int>> scored;
    scored.reserve (all.size());
    for (int i = 0; i < (int) all.size(); ++i)
    {
        if (q.isEmpty())
        {
            scored.push_back ({ 0, i });
            continue;
        }
        const auto& it = all[(size_t) i];
        const int sTitle = fuzzyScore (q, it.title);
        const int sCat = fuzzyScore (q, it.category + " " + it.title + " " + it.detail);
        const int s = juce::jmax (sTitle >= 0 ? sTitle + 150 : -1, sCat);
        if (s >= 0)
            scored.push_back ({ s, i });
    }

    if (q.isNotEmpty())
    {
        std::stable_sort (scored.begin(), scored.end(), [] (const auto& a, const auto& b)
        {
            return a.first > b.first;
        });
    }

    std::vector<int> out;
    out.reserve (scored.size());
    for (const auto& p : scored)
        out.push_back (p.second);
    return out;
}

CommandPalette::~CommandPalette() = default;

CommandPalette::CommandPalette (std::vector<CommandPaletteItem> items, std::function<void()> onDismiss)
    : allItems (std::move (items)), dismissCb (std::move (onDismiss))
{
    setWantsKeyboardFocus (true);

    const auto& t = Theme::p();
    searchBox.setFont (Theme::ui (14.5f));
    searchBox.setIndents (12, 8);
    searchBox.setColour (juce::TextEditor::backgroundColourId, t.well);
    searchBox.setColour (juce::TextEditor::textColourId, t.text);
    searchBox.setColour (juce::TextEditor::outlineColourId, t.line);
    searchBox.setColour (juce::TextEditor::focusedOutlineColourId, t.accent);
    searchBox.setTextToShowWhenEmpty ("Type a scene, track, sound pad, strip, or command...   (Esc to close)", t.textFaint);
    searchBox.onTextChange = [this] { rebuildFilter(); };
    searchBox.onReturnKey = [this] { executeSelected(); };
    searchBox.onEscapeKey = [this] { dismiss(); };
    searchBox.addKeyListener (this);
    addAndMakeVisible (searchBox);

    list = std::make_unique<ResultList> (*this);
    addAndMakeVisible (*list);
    rebuildFilter();
}

void CommandPalette::focusSearch()
{
    searchBox.grabKeyboardFocus();
}

void CommandPalette::visibilityChanged()
{
    if (isVisible())
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<CommandPalette> (this)]
        {
            if (safe != nullptr) safe->focusSearch();
        });
}

void CommandPalette::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (juce::Colours::black.withAlpha (0.52f));

    if (! modalCard.isEmpty())
    {
        g.setColour (juce::Colours::black.withAlpha (0.42f));
        g.fillRoundedRectangle (modalCard.toFloat().translated (0.0f, 6.0f), 10.0f);
        g.setColour (t.panel);
        g.fillRoundedRectangle (modalCard.toFloat(), 10.0f);
        g.setColour (t.accent.withAlpha (0.55f));
        g.drawRoundedRectangle (modalCard.toFloat().reduced (0.5f), 10.0f, 1.2f);
    }
}

void CommandPalette::resized()
{
    const int w = juce::jmin (580, juce::jmax (320, getWidth() - 48));
    const int rowCount = juce::jlimit (1, 9, (int) filteredIndices.size());
    const int h = juce::jmin (getHeight() - 48, 66 + rowCount * 38 + 10);
    const int y = juce::jmax (24, getHeight() / 6);
    modalCard = juce::Rectangle<int> ((getWidth() - w) / 2, y, w, h);

    auto inner = modalCard.reduced (12, 10);
    searchBox.setBounds (inner.removeFromTop (38));
    inner.removeFromTop (8);
    list->setBounds (inner);
}

void CommandPalette::mouseDown (const juce::MouseEvent& e)
{
    if (! modalCard.contains (e.getPosition()))
        dismiss();
}

bool CommandPalette::keyPressed (const juce::KeyPress& key, juce::Component*)
{
    return keyPressed (key);
}

bool CommandPalette::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        dismiss();
        return true;
    }
    if (key == juce::KeyPress::downKey || key == juce::KeyPress::upKey)
    {
        const int n = (int) filteredIndices.size();
        if (n > 0)
        {
            int cur = list->getSelectedRow();
            cur = key == juce::KeyPress::downKey ? (cur + 1) % n : (cur - 1 + n) % n;
            list->selectRow (cur);
        }
        return true;
    }
    if (key == juce::KeyPress::returnKey)
    {
        executeSelected();
        return true;
    }
    return false;
}

void CommandPalette::rebuildFilter()
{
    filteredIndices = rankItems (allItems, searchBox.getText());
    list->updateContent();
    if (! filteredIndices.empty())
        list->selectRow (0);
    resized();
    repaint();
}

void CommandPalette::executeSelected()
{
    const int row = list->getSelectedRow();
    std::function<void()> fn;
    if (juce::isPositiveAndBelow (row, (int) filteredIndices.size()))
        fn = allItems[(size_t) filteredIndices[(size_t) row]].run;
    // Dismissing deletes this palette, and we may be inside its list's click or its text box's
    // key handler, so let that event finish first.
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<CommandPalette> (this), fn]
    {
        if (safe == nullptr)
            return;
        safe->dismiss();
        if (fn)
            fn();
    });
}

void CommandPalette::dismiss()
{
    if (dismissCb)
        dismissCb();
}
