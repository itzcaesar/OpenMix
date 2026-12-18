#pragma once

#include "ui/DeskEvents.h"
#include "ui/Widgets.h"
#include <array>

namespace VisibilityMenu
{
    // Sections and individual buttons share the same two scopes. Only remember
    // controls this action hid so Undo preserves the rest of the current layout.
    template <class View, size_t N>
    void addHideItems (juce::PopupMenu& menu, View& owner, const std::array<View*, N>& views,
                       const juce::String& kind, const juce::String& name, int bit)
    {
        using SafeView = juce::Component::SafePointer<View>;
        auto hide = [target = SafeView (&owner), &views, kind, name, bit] (bool every)
        {
            if (target == nullptr) return;
            std::vector<SafeView> changed;
            for (auto* v : views)
            {
                if (v == nullptr || (! every && v != target.getComponent())) continue;
                const int mask = v->getCollapsedMask();
                if ((mask & bit) != 0) continue;
                changed.emplace_back (v);
                v->setCollapsedMask (mask | bit, false);
            }
            if (changed.empty()) return;
            if (target->onLayoutChanged) target->onLayoutChanged();
            DeskEvents::showToast (name + " hidden" + (every ? " on every " + kind : juce::String()), [changed, bit]
            {
                SafeView last;
                for (auto& v : changed)
                    if (v != nullptr)
                    {
                        v->setCollapsedMask (v->getCollapsedMask() & ~bit, false);
                        last = v;
                    }
                if (last != nullptr && last->onLayoutChanged) last->onLayoutChanged();
            });
        };
        menu.addSeparator();
        menu.addItem ("Hide on this " + kind, [hide] { hide (false); });
        menu.addItem ("Hide on every " + kind, [hide] { hide (true); });
    }

    template <class View, size_t N>
    juce::PopupMenu processorMenu (juce::TextButton& button, View& owner, const std::array<View*, N>& views,
                                   const juce::String& kind, const juce::String& name, int bit)
    {
        juce::PopupMenu menu;
        menu.addSectionHeader (name);
        menu.addItem ("Open settings...", button.onClick);
        addHideItems (menu, owner, views, kind, name, bit);
        menu.addItem ("Restore from Show on this " + kind + " > Built-in controls", false, false, [] {});
        return menu;
    }

    template <class View, size_t N>
    void attachProcessorMenu (StripKey& button, View& owner, const std::array<View*, N>& views,
                              const juce::String& kind, const juce::String& name, int bit,
                              std::function<void()> reset = {})
    {
        button.onSecondary = [&button, &owner, &views, kind, name, bit, reset]
        {
            auto menu = processorMenu (button, owner, views, kind, name, bit);
            if (reset)
            {
                menu.addSeparator();
                menu.addItem ("Reset " + name, reset);
            }
            const auto options = juce::PopupMenu::Options().withTargetComponent (button).withDeletionCheck (button);
            menu.showMenuAsync (button.isMouseOver() ? options.withMousePosition() : options);
        };
    }
}
