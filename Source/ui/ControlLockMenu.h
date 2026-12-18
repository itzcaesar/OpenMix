#pragma once

#include "app/Session.h"
#include "engine/MixerEngine.h"

// Lock state belongs to the desk slot, never to a preset or scene.
inline void addControlLockMenu (juce::PopupMenu& menu, MixerEngine& engine, ControlLocks& locks,
                                bool input, std::function<void()> refresh)
{
    juce::PopupMenu choices;
    const auto save = [&engine, refresh]
    {
        refresh();
        engine.externalChanges.fetch_add (1);
        Session::save (engine);
    };
    const auto item = [&] (const char* name, int flag)
    {
        choices.addItem (name, true, locks.has (flag), [&locks, flag, save]
        {
            locks.mask.fetch_xor (flag);
            save();
        });
    };
    choices.addSectionHeader ("Prevent desk and remote edits");
    item ("Fader", ControlLocks::Fader);
    item ("Mute", ControlLocks::Mute);
    if (input)
    {
        item ("Solo and solo-safe", ControlLocks::Solo);
        item ("Input gain", ControlLocks::Gain);
    }
    item (input ? "Sends and routing" : "Bus feeds and monitor", ControlLocks::Routing);
    item ("Processing, inserts and voice pad", ControlLocks::Processing);
    item (input ? "Source and app assignments" : "Output device", ControlLocks::Device);
    choices.addSeparator();
    choices.addItem ("Clear individual locks", locks.mask.load() != 0, false, [&locks, save]
    {
        locks.mask.store (0);
        save();
    });
    menu.addSubMenu ("Control locks", choices, true, juce::Image(), locks.mask.load() != 0);
}
